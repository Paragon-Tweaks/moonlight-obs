# Reproducing a backwards GPU frame on Windows

This opt-in test calls the production D3D11 converter on a private GPU device. It needs Windows, a GPU with NV12 video processing, D3D11 shared fences and D3D12 support on the same adapter. Only this test needs D3D12, to signal a fence from the CPU. OBS, Sunshine, FFmpeg and a live stream are unnecessary.

## Run the regression test

Use the Windows x64 build with `MOONLIGHT_OBS_BUILD_TESTS=ON`. From the root of the configured project, run the following in PowerShell.

```powershell
cmake --build --preset windows-x64 --config RelWithDebInfo --target moonlight-frame-order
.\build_x64\RelWithDebInfo\moonlight-frame-order.exe 100 450
.\build_x64\RelWithDebInfo\moonlight-frame-order.exe 100 reader
.\build_x64\RelWithDebInfo\moonlight-frame-order.exe 100 four
```

### Delayed conversion

For the first command, the arguments are the trial count (1–200) and delay in microseconds (100–1500). Defaults are 50 and 450. For a wider timing range, repeat with 250, 750 and 1100 microseconds. Keep the GPU free of competing workloads during this check. The test briefly requests a 1 ms timer period in its own process.

1. Submit four increasingly bright NV12 images marked 138 through 141 at the converter's 60 FPS wait budget. These numbers are test IDs carried in the timestamp field.
2. Pause the private D3D11 queue before image 139. After 139 times out, begin submitting 140 and release the fence on a second thread after the requested delay. A safety timeout also releases the fence if the driver blocks.
3. Submit 141 to pick up any remaining completion. Open the shared textures on a second D3D11 device and read a pixel from each. Check both metadata and pixel order. No query return values or output textures are substituted.
4. Count trials where 139 deferred, 140 and 141 returned ready, and all four images were delivered. Other timings are counted as incomplete. Fewer than 90% exercised trials cannot pass.

The v0.3.2 converter could publish **138, 140, 139, 141**. Its check for a pending completion ran before the next submission. Image 139 could finish during the wait for 140, then get published with 141. The fixed converter checks the oldest pending queries after the wait, delivering **138, 139, 140, 141**. The brightness values should also increase, roughly 28, 84, 140 and 196.

### Delayed read

Use `reader` in place of the delay. This holds the second device's copy of a dark image behind a fence. The CPU latch advances as the producer makes one full pass through its eight slots with a brighter image. Only then does the second device read the pixel. A 200 ms safety timeout releases the fence on a blocked driver. The test excludes timeouts and incomplete submissions from coverage.

With the historical latch alone, the first slot can be overwritten and the pixel can change from about 28 to 196. The new graphics-side queries keep the old slot reserved until its last read completes. A passing test reads about 28, reports `overwritten 0` and confirms that completed reads release their slots.

### Return to the picture from four draws earlier

Use `four` to identify an overwrite even when the source only selects increasing frame IDs. The converter writes twelve different NV12 images, 0 through 11. The reader queues five copies of the actual shared textures, selecting 0, 1, 2, 3 and 8. The jump to 8 represents a burst arriving between draws. The producer is allowed to finish frame 11 before the reader resumes.

With only the current latch protected, the producer can overwrite all four previously drawn slots on its second pass. The first and fifth draws can then both show 8, with three distinct pictures in between. The program reads the brightness of each copy on the second device and reconstructs its ID.

| Test build | Requested | Typical pixels decoded as IDs |
| --- | --- | --- |
| v0.3.2 | 0, 1, 2, 3, 8 | 8, 9, 10, 11, 8 |
| Fixed | 0, 1, 2, 3, 8 | 0, 1, 2, 3, 8 |

A pass requires all measured images to match their requests and at least 90% coverage. This test isolates texture lifetime. Its inputs are generated locally and the fence controls ordering, so the elapsed time per trial does not model network latency.

### Results

| Exit code | Meaning |
| --- | --- |
| 0 | Passed with adequate coverage and matching pixels |
| 1 | Backwards pixels, wrong ID order, overwritten image or stuck read reservation |
| 2 | Hardware, API or conversion failure |
| 3 | Too few exercised trials or mismatched pixel values |

## Compare with v0.3.2

To test the historical converter without changing the checkout, run the following from the repository root in a Visual Studio x64 Developer PowerShell. This uses the same test source. `LEGACY` selects the v0.3.2 call signature and its original pending-then-current callback order. For the reader tests it releases the old latch when a newer frame is selected, as v0.3.2 did with an empty FIFO.

```powershell
$baseline = Join-Path $env:TEMP ("moonlight-order-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $baseline | Out-Null
git archive --format=tar -o "$baseline\baseline.tar" 24b688753ce7c2c9f8654bd41e13172adad300ff src/stream
tar -xf "$baseline\baseline.tar" -C $baseline
$root = (Get-Location).Path
Push-Location $baseline
try {
    cl.exe /nologo /EHsc /std:c++20 /O2 /MT /DNOMINMAX /DLEGACY /Isrc/stream `
        "/I$root\deps\moonlight-common-c\src" "$root\tests\frame-order.cpp" `
        src/stream/d3d11-zerocopy.cpp /Fe:release.exe /link d3d11.lib d3d12.lib dxgi.lib winmm.lib
    if ($LASTEXITCODE -ne 0) { throw "Build failed" }
    .\release.exe 100 450
    .\release.exe 100 reader
    .\release.exe 100 four
} finally {
    Pop-Location
}
```

A backwards result on the historical build is a positive control. These checks isolate two specific GPU timing failures. They cannot identify unrelated hitches in a broadcast. For an end-to-end check, use the same 60 FPS moving marker and a slowly moving edge against a static background on both builds. Compare the actual OBS output frame by frame, accounting for marker wrap, ordinary holds and skipped frames separately. A decoder FPS reading alone cannot show motion direction.
