/*
 * moonlight-obs - controlled GPU completion test for Windows
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Submit actual NV12 -> BGRA blits with monotonically increasing luma and IDs.
 * A shared fence holds frame 139 past its wait and into the submission of 140.
 * No simulated query responses, texture substitution or decoder source edits.
 */
#include "d3d11-zerocopy.hpp"
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using namespace moonlight_obs;
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

#define REQUIRE_HR(call)                                                                                         \
	do {                                                                                                     \
		const HRESULT rc_ = (call);                                                                      \
		if (FAILED(rc_)) {                                                                               \
			std::printf("Failed line %d HRESULT %08lx\n", __LINE__, static_cast<unsigned long>(rc_)); \
			return 2;                                                                                \
		}                                                                                                \
	} while (0)

// Hold the reader's context until the producer has made a full lap. In the
// five-draw test we skip ahead on the fifth draw, as after a delivery burst.
// The requested sequence never goes backwards. All IDs come from real pixels.
template<typename Send>
int testReader(int trials, bool four, ID3D12Device *cpu, ID3D12Fence *gate, ID3D11Device *reader,
	       ID3D11DeviceContext *ctx, ID3D11Texture2D *stage, D3D11ZeroCopy &converter,
	       std::vector<GpuSharedFrame> &out, Send send)
{
	ComPtr<ID3D11Device5> device;
	ComPtr<ID3D11DeviceContext4> delayed;
	REQUIRE_HR(reader->QueryInterface(IID_PPV_ARGS(&device)));
	REQUIRE_HR(ctx->QueryInterface(IID_PPV_ARGS(&delayed)));
	HANDLE shared = nullptr;
	REQUIRE_HR(cpu->CreateSharedHandle(gate, nullptr, GENERIC_ALL, nullptr, &shared));
	ComPtr<ID3D11Fence> fence;
	const auto opened = device->OpenSharedFence(shared, IID_PPV_ARGS(&fence));
	CloseHandle(shared);
	REQUIRE_HR(opened);

	static_assert(D3D11ZeroCopy::kSharedSlotCount == 8);
	constexpr unsigned requested[] = {0, 1, 2, 3, 8};
	const unsigned draws = four ? 5 : 1;
	const unsigned last = four ? 11 : 8;
	ComPtr<ID3D11Texture2D> stages[5];
	stages[0] = stage;
	D3D11_TEXTURE2D_DESC desc{};
	stage->GetDesc(&desc);
	for (unsigned j = 1; j < draws; ++j)
		REQUIRE_HR(reader->CreateTexture2D(&desc, nullptr, &stages[j]));

	int exercised = 0, overwritten = 0, returns = 0;
#ifndef LEGACY
	D3D11TextureReads reads;
#endif
	for (int n = 1; n <= trials; ++n) {
		out.clear();
		converter.setReservedSlotMask(0);
		const auto first = send(0);
		if (first == ZeroCopyStatus::Failed)
			return 2;
		if (first != ZeroCopyStatus::Ready || out.size() != 1) {
			converter.reset();
			continue;
		}
		std::atomic<bool> release{false};
		bool timedOut = false;
		HRESULT signal = S_OK;
		std::thread worker([&] {
			auto deadline = Clock::now() + 200ms;
			while (!release && Clock::now() < deadline)
				std::this_thread::sleep_for(1ms);
			timedOut = !release;
			signal = gate->Signal(n);
		});
		const auto waited = delayed->Wait(fence.Get(), n);
		ZeroCopyStatus status = ZeroCopyStatus::Ready;
		ComPtr<ID3D11Texture2D> images[5];
		unsigned queued = 0;
		HRESULT openResult = S_OK;
		for (unsigned i = 0; i <= last; ++i) {
			if (i > 0)
				status = send(four ? i : 3);
			if (status != ZeroCopyStatus::Ready || out.size() != i + 1)
				break;
			const bool draw = queued < draws && i == requested[queued];
			// The single-read test advances the CPU latch on each conversion.
			// In four-frame mode only the five draws advance it. Intervening
			// frames are converted but never presented.
			if (four && !draw)
				continue;
			const auto &frame = out.back();
			const uint32_t slot = frame.slotIndex;
			uint32_t mask = 1u << slot;
#ifndef LEGACY
			if (!reads.prepare(reader, slot)) {
				status = ZeroCopyStatus::Failed;
				break;
			}
#endif
			if (draw) {
				openResult = reader->OpenSharedResource(
					reinterpret_cast<HANDLE>(static_cast<uintptr_t>(frame.sharedHandle)),
					IID_PPV_ARGS(&images[queued]));
				if (FAILED(openResult))
					break;
				ctx->CopyResource(stages[queued].Get(), images[queued].Get());
#ifndef LEGACY
				reads.finishDraw(slot);
#endif
				ctx->Flush();
				++queued;
			}
#ifndef LEGACY
			mask |= reads.pendingMask();
#endif
			converter.setReservedSlotMask(mask);
		}
		release = true;
		worker.join();
		REQUIRE_HR(waited);
		REQUIRE_HR(signal);
		REQUIRE_HR(openResult);
		if (status == ZeroCopyStatus::Failed)
			return 2;
		int pixels[5] = {};
		for (unsigned j = 0; j < queued; ++j) {
			D3D11_MAPPED_SUBRESOURCE data{};
			REQUIRE_HR(ctx->Map(stages[j].Get(), 0, D3D11_MAP_READ, 0, &data));
			pixels[j] = static_cast<const unsigned char *>(data.pData)[0];
			ctx->Unmap(stages[j].Get(), 0);
		}
#ifndef LEGACY
		// Poll from a slot that wasn't drawn. A completed read must eventually
		// release its reservation, even when several draws were in flight.
		uint32_t other = 0;
		while (reads.pendingMask() & (1u << other))
			++other;
		const auto limit = Clock::now() + 100ms;
		do {
			if (!reads.prepare(reader, other))
				return 2;
		} while (reads.pendingMask() && Clock::now() < limit);
		if (reads.pendingMask()) {
			std::puts("Completed read never released its slot");
			return 1;
		}
#endif
		if (timedOut || status != ZeroCopyStatus::Ready || out.size() != last + 1 || queued != draws) {
			converter.reset();
			continue;
		}
		if (four) {
			// The twelve input slices are studio-range gray Y=28+16*ID.
			// Recover the ID from full-range gray, rounding to the nearest step.
			int ids[5] = {};
			bool wrong = false;
			for (unsigned j = 0; j < draws; ++j) {
				ids[j] = ((pixels[j] - 14) * 219 + 8 * 255) / (16 * 255);
				const int expected = static_cast<int>((12 + 16 * requested[j]) * 255 + 109) / 219;
				if (std::abs(pixels[j] - expected) > 7)
					wrong = true;
			}
			if (exercised < 3)
				std::printf("test %d: requested 0 1 2 3 8, read %d %d %d %d %d\n", n, ids[0], ids[1],
					    ids[2], ids[3], ids[4]);
			if (ids[0] < ids[1] && ids[1] < ids[2] && ids[2] < ids[3] && ids[4] == ids[0])
				++returns;
			if (wrong)
				++overwritten;
		} else {
			if (exercised < 3)
				std::printf("test %d: held slot %u, wrapped to %u, expected gray 28, read %d\n", n,
					    out.front().slotIndex, out.back().slotIndex, pixels[0]);
			if (std::abs(pixels[0] - 28) > 8)
				++overwritten;
		}
		++exercised;
	}
	std::printf("attempts %d, exercised %d, overwritten %d, incomplete %d", trials, exercised, overwritten,
		    trials - exercised);
	if (four)
		std::printf(", four_back %d", returns);
	std::puts("");
	if (overwritten || returns)
		return 1;
	return exercised * 10 < trials * 9 ? 3 : 0;
}

int main(int argc, char **argv)
{
	const int trials = argc > 1 ? std::clamp(std::atoi(argv[1]), 1, 200) : 50;
	const int offsetUs = argc > 2 ? std::clamp(std::atoi(argv[2]), 100, 1500) : 450;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	REQUIRE_HR(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
				     nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context));
	ComPtr<ID3D11Device5> dev5;
	ComPtr<ID3D11DeviceContext4> ctx4;
	ComPtr<ID3D11VideoDevice> video;
	ComPtr<ID3D11VideoContext> vp;
	REQUIRE_HR(device.As(&dev5));
	REQUIRE_HR(context.As(&ctx4));
	REQUIRE_HR(device.As(&video));
	REQUIRE_HR(context.As(&vp));
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	REQUIRE_HR(device.As(&dxgi));
	REQUIRE_HR(dxgi->GetAdapter(&adapter));
	ComPtr<ID3D12Device> cpu;
	ComPtr<ID3D12Fence> gate;
	ComPtr<ID3D11Fence> queue;
	REQUIRE_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&cpu)));
	REQUIRE_HR(cpu->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gate)));
	HANDLE shared = nullptr;
	REQUIRE_HR(cpu->CreateSharedHandle(gate.Get(), nullptr, GENERIC_ALL, nullptr, &shared));
	const auto opened = dev5->OpenSharedFence(shared, IID_PPV_ARGS(&queue));
	CloseHandle(shared);
	REQUIRE_HR(opened);

	constexpr UINT w = 320, h = 192;
	const bool four = argc > 2 && std::strcmp(argv[2], "four") == 0;
	const unsigned slices = four ? 12 : 4;
	std::vector<unsigned char> planes[12];
	D3D11_SUBRESOURCE_DATA src[12]{};
	for (unsigned i = 0; i < slices; i++) {
		planes[i].resize(w * h * 3 / 2, 128);
		std::fill_n(planes[i].begin(), w * h, static_cast<unsigned char>(four ? 28 + i * 16 : 40 + i * 48));
		src[i].pSysMem = planes[i].data();
		src[i].SysMemPitch = w;
	}
	D3D11_TEXTURE2D_DESC input{};
	input.Width = w;
	input.Height = h;
	input.MipLevels = 1;
	input.ArraySize = slices;
	input.Format = DXGI_FORMAT_NV12;
	input.SampleDesc.Count = 1;
	input.BindFlags = D3D11_BIND_DECODER;
	ComPtr<ID3D11Texture2D> tex;
	REQUIRE_HR(device->CreateTexture2D(&input, src, &tex));

	// Independently read pixels via the shared handles as an OBS device would.
	ComPtr<ID3D11Device> reader;
	ComPtr<ID3D11DeviceContext> readContext;
	REQUIRE_HR(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
				     &reader, nullptr, &readContext));
	D3D11_TEXTURE2D_DESC readback = input;
	readback.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	readback.ArraySize = 1;
	readback.BindFlags = 0;
	readback.Usage = D3D11_USAGE_STAGING;
	readback.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> stage;
	REQUIRE_HR(reader->CreateTexture2D(&readback, nullptr, &stage));

	D3D11ZeroCopy converter;
	std::vector<GpuSharedFrame> out;
	out.reserve(16);
	auto send = [&](unsigned frame) {
#ifdef LEGACY
		GpuSharedFrame current{}, earlier{};
		bool pending = false;
		auto status = converter.processRawTexture(device.Get(), context.Get(), video.Get(), vp.Get(), tex.Get(),
							  frame, w, h, false, false, COLORSPACE_REC_709, 138 + frame,
							  current, 16667, &earlier, &pending);
		if (status == ZeroCopyStatus::Ready) {
			if (pending)
				out.push_back(earlier);
			out.push_back(current);
		}
#else
		D3D11FrameQueue::Batch batch;
		auto status = converter.processRawTexture(device.Get(), context.Get(), video.Get(), vp.Get(), tex.Get(),
							  frame, w, h, false, false, COLORSPACE_REC_709, 138 + frame,
							  batch, 16667);
		for (unsigned i = 0; i < batch.count; ++i)
			out.push_back(batch.frames[i]);
#endif
		return status;
	};
	timeBeginPeriod(1);
	if (four || (argc > 2 && std::strcmp(argv[2], "reader") == 0)) {
		const int result = testReader(trials, four, cpu.Get(), gate.Get(), reader.Get(), readContext.Get(),
					      stage.Get(), converter, out, send);
		timeEndPeriod(1);
		return result;
	}
	int exercised = 0, reversed = 0, badPixels = 0, badOrder = 0, incomplete = 0;
	std::printf("Offset %d us, 60 FPS input\n", offsetUs);
	for (int n = 1; n <= trials; n++) {
		const uint64_t value = static_cast<uint64_t>(n);
		out.clear();
		const auto first = send(0);
		if (first == ZeroCopyStatus::Failed) {
			std::printf("Initial video processor conversion failed\n");
			return 2;
		}
		if (first != ZeroCopyStatus::Ready || out.size() != 1) {
			++incomplete;
			converter.reset();
			continue;
		}
		// The independent CPU signal also has a 100 ms safety timeout, so
		// a blocking driver cannot leave this test device waiting indefinitely.
		std::atomic<bool> armed{false}, release{false};
		HRESULT signal = S_OK;
		std::thread worker([&] {
			auto limit = Clock::now() + 100ms;
			armed = true;
			while (!release && Clock::now() < limit)
				std::this_thread::yield();
			auto when = Clock::now() + std::chrono::microseconds(offsetUs);
			while (Clock::now() < when)
				YieldProcessor();
			signal = gate->Signal(value);
		});
		while (!armed)
			std::this_thread::yield();
		const auto waited = ctx4->Wait(queue.Get(), value);
		const auto blocked = send(1);
		release = true;
		const auto next = send(2);
		worker.join();
		REQUIRE_HR(waited);
		REQUIRE_HR(signal);
		const auto last = send(3);
		if (blocked == ZeroCopyStatus::Failed || next == ZeroCopyStatus::Failed ||
		    last == ZeroCopyStatus::Failed) {
			std::printf("Video processor conversion failed at trial %d\n", n);
			return 2;
		}
		if (blocked != ZeroCopyStatus::Deferred || next != ZeroCopyStatus::Ready ||
		    last != ZeroCopyStatus::Ready || out.size() != 4) {
			++incomplete;
			converter.reset();
			continue;
		}
		unsigned pixels[4] = {};
		bool backwards = false, outOfOrder = false;
		for (unsigned j = 0; j < out.size(); ++j) {
			auto &frame = out[j];
			ComPtr<ID3D11Texture2D> sharedImage;
			REQUIRE_HR(reader->OpenSharedResource(
				reinterpret_cast<HANDLE>(static_cast<uintptr_t>(frame.sharedHandle)),
				IID_PPV_ARGS(&sharedImage)));
			readContext->CopyResource(stage.Get(), sharedImage.Get());
			D3D11_MAPPED_SUBRESOURCE copy{};
			REQUIRE_HR(readContext->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &copy));
			pixels[j] =
				static_cast<const unsigned char *>(copy.pData)[(h / 2) * copy.RowPitch + 4 * (w / 2)];
			readContext->Unmap(stage.Get(), 0);
			if (j && pixels[j] < pixels[j - 1])
				backwards = true;
			if (frame.timestampNs != 138 + j)
				outOfOrder = true;
			// Studio range Y = 40 + 48*i, converted to full-range gray.
			const int expected = 28 + 56 * (static_cast<int>(frame.timestampNs) - 138);
			if (std::abs(static_cast<int>(pixels[j]) - expected) > 8)
				++badPixels;
		}
		if (exercised < 3)
			std::printf("test %d: frames %llu %llu %llu %llu, pixels %u %u %u %u\n", n, out[0].timestampNs,
				    out[1].timestampNs, out[2].timestampNs, out[3].timestampNs, pixels[0], pixels[1],
				    pixels[2], pixels[3]);
		++exercised;
		if (backwards)
			++reversed;
		if (outOfOrder)
			++badOrder;
	}
	timeEndPeriod(1);
	std::printf("attempts %d, exercised %d, reversed %d, out_of_order %d, bad_pixels %d, incomplete %d\n", trials,
		    exercised, reversed, badOrder, badPixels, incomplete);
	if (badOrder || reversed)
		return 1;
	return badPixels || exercised * 10 < trials * 9 ? 3 : 0;
}
