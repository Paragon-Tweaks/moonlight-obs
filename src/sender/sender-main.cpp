/*
 * moonlight-obs - Moonlight OBS Sender (Gaming PC Companion & Native Pairing App)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "sunshine-api.hpp"
#include "sender-i18n.hpp"
#include "update/update-checker.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif

#ifndef MOONLIGHT_SENDER_VERSION
#define MOONLIGHT_SENDER_VERSION "0.3.1"
#endif

using namespace moonlight_sender;

namespace {

constexpr UINT WM_APP_POLL_RESULT = WM_APP + 1;
constexpr UINT WM_APP_ACTION_RESULT = WM_APP + 2;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 3;
constexpr UINT WM_APP_RESTART_NEED_UAC = WM_APP + 4;
constexpr UINT WM_APP_RESET_NEED_UAC = WM_APP + 5;
constexpr UINT WM_APP_UPD_DL_PROGRESS = WM_APP + 6;
constexpr UINT WM_APP_UPD_DL_VERIFYING = WM_APP + 7;
constexpr UINT WM_APP_UPD_DL_DONE = WM_APP + 8;
constexpr UINT WM_APP_DRAIN_PENDING_UPDATE = WM_APP + 9;
constexpr UINT WM_APP_WEB_LOGIN_DONE = WM_APP + 10;

constexpr UINT_PTR IDT_FEEDBACK_CLEAR = 101;
constexpr UINT_PTR IDT_STARTUP_UPDATE = 102;
constexpr UINT_PTR IDT_UPD_PULSE = 103;

enum ControlId {
	IDC_BTN_COPY_IP = 1001,
	IDC_BTN_RESTART_SVC = 1002,
	IDC_CHK_AUTO_OPT = 1003,
	IDC_BTN_OPTIMIZE = 1004,
	IDC_BTN_ADVANCED = 1005,
	IDC_EDIT_PIN = 1006,
	IDC_EDIT_DEVNAME = 1007,
	IDC_BTN_PAIR = 1008,
	IDC_BTN_CANCEL_PAIR = 1009,
	IDC_EDIT_USER = 1010,
	IDC_EDIT_PASS = 1011,
	IDC_BTN_LOGIN = 1012,
	IDC_BTN_RESET_LOGIN = 1018,
	IDC_LIST_CLIENTS = 1013,
	IDC_BTN_UNPAIR = 1014,
	IDC_BTN_REFRESH = 1015,
	IDC_BTN_WEBUI = 1016,
	IDC_BTN_UPDATES = 1017,
	IDC_BTN_WEBUI_LOGIN = 1019,
	// Advanced dialog controls
	IDC_ADV_COMBO_PRESET = 2001,
	IDC_ADV_COMBO_NIC = 2002,
	IDC_ADV_BTN_APPLY = 2003,
	IDC_ADV_BTN_CANCEL = 2004,
	IDC_ADV_CHK_STARTUP_UPDATES = 2005,
	IDC_ADV_COMBO_MONITOR = 2006,
	// Update dialog controls
	IDC_UPD_EDIT_NOTES = 2101,
	IDC_UPD_BTN_GITHUB = 2102,
	IDC_UPD_BTN_DISMISS = 2103,
	IDC_UPD_BTN_INSTALL = 2104,
	// Sunshine Web UI Login dialog controls
	IDC_LOGIN_BTN_COPY_USER = 2201,
	IDC_LOGIN_BTN_TOGGLE_PASS = 2202,
	IDC_LOGIN_BTN_COPY_PASS = 2203,
	IDC_LOGIN_EDIT_NEW_USER = 2204,
	IDC_LOGIN_EDIT_NEW_PASS = 2205,
	IDC_LOGIN_EDIT_CONFIRM_PASS = 2206,
	IDC_LOGIN_BTN_UPDATE = 2207,
	IDC_LOGIN_BTN_OPEN_WEBUI = 2208,
	IDC_LOGIN_BTN_CLOSE = 2209,
};

// Calm, flat dark UI palette (no harsh bright accents; amber reserved strictly for warnings)
constexpr COLORREF kColBg = RGB(18, 20, 25);
constexpr COLORREF kColCard = RGB(26, 29, 36);
constexpr COLORREF kColCardBorder = RGB(44, 48, 60);
constexpr COLORREF kColNoteBg = RGB(21, 23, 29);
constexpr COLORREF kColInputBg = RGB(15, 17, 22);
constexpr COLORREF kColInputBorder = RGB(52, 57, 70);
constexpr COLORREF kColFocusBorder = RGB(104, 122, 150);
constexpr COLORREF kColBtnBg = RGB(39, 43, 53);
constexpr COLORREF kColBtnHover = RGB(49, 54, 67);
constexpr COLORREF kColBtnBorder = RGB(58, 64, 78);
constexpr COLORREF kColPrimaryBg = RGB(54, 63, 80);
constexpr COLORREF kColPrimaryHover = RGB(66, 77, 98);
constexpr COLORREF kColPrimaryBorder = RGB(84, 97, 122);
constexpr COLORREF kColCheckFill = RGB(74, 86, 108);
constexpr COLORREF kColCheckBorder = RGB(104, 120, 148);
constexpr COLORREF kColText = RGB(236, 239, 244);
constexpr COLORREF kColMuted = RGB(150, 157, 172);
constexpr COLORREF kColGreen = RGB(74, 178, 116);
constexpr COLORREF kColAmber = RGB(235, 158, 52);
constexpr COLORREF kColRed = RGB(214, 92, 92);

Gdiplus::Color toGpColor(COLORREF c, BYTE a = 255)
{
	return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

void gpAddRoundRect(Gdiplus::GraphicsPath &path, float x, float y, float w, float h, float r)
{
	float d = std::min(r * 2.0f, std::min(w, h));
	if (d <= 0.5f) {
		path.AddRectangle(Gdiplus::RectF(x, y, w, h));
		return;
	}
	path.AddArc(x, y, d, d, 180.0f, 90.0f);
	path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
	path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
	path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
	path.CloseFigure();
}

void drawRoundedRect(HDC hdc, const RECT &rc, int radius, COLORREF fill, COLORREF border, int borderWidth = 1)
{
	Gdiplus::Graphics g(hdc);
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

	float bw = static_cast<float>(std::max(1, borderWidth));
	float inset = bw * 0.5f;
	float x = static_cast<float>(rc.left) + inset;
	float y = static_cast<float>(rc.top) + inset;
	float w = std::max(1.0f, static_cast<float>(rc.right - rc.left) - bw);
	float h = std::max(1.0f, static_cast<float>(rc.bottom - rc.top) - bw);

	Gdiplus::GraphicsPath path;
	gpAddRoundRect(path, x, y, w, h, static_cast<float>(radius));

	Gdiplus::SolidBrush fillBr(toGpColor(fill));
	g.FillPath(&fillBr, &path);

	if (borderWidth > 0) {
		Gdiplus::Pen pen(toGpColor(border), bw);
		g.DrawPath(&pen, &path);
	}
}

void drawAntialiasedDot(HDC hdc, float cx, float cy, float radius, COLORREF col)
{
	Gdiplus::Graphics g(hdc);
	g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	Gdiplus::SolidBrush br(toGpColor(col));
	g.FillEllipse(&br, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
}

std::wstring utf8ToWide(const std::string &s)
{
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

std::wstring trW(StrId id)
{
	return utf8ToWide(tr(id));
}

std::wstring trFmtW(StrId id, const std::string &a1)
{
	return utf8ToWide(trFmt(id, a1));
}

std::wstring trFmtW(StrId id, const std::string &a1, const std::string &a2)
{
	return utf8ToWide(trFmt(id, a1, a2));
}

std::string wideToUtf8(const std::wstring &w)
{
	if (w.empty())
		return {};
	int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	if (len <= 0)
		return {};
	std::string out(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
	return out;
}

std::string getEditTextUtf8(HWND hwnd)
{
	int len = GetWindowTextLengthW(hwnd);
	if (len <= 0)
		return {};
	std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
	GetWindowTextW(hwnd, buf.data(), len + 1);
	buf.resize(static_cast<size_t>(len));
	return wideToUtf8(buf);
}

void copyTextToClipboard(HWND owner, const std::string &text)
{
	std::wstring w = utf8ToWide(text);
	if (!OpenClipboard(owner))
		return;
	EmptyClipboard();
	size_t bytes = (w.size() + 1) * sizeof(wchar_t);
	HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (hMem) {
		void *dst = GlobalLock(hMem);
		if (dst) {
			memcpy(dst, w.c_str(), bytes);
			GlobalUnlock(hMem);
			SetClipboardData(CF_UNICODETEXT, hMem);
		}
	}
	CloseClipboard();
}

struct ActionMessage {
	bool ok = false;
	std::string text;
	bool updateOptState = false;
	bool clearPass = false;
	bool reloadCreds = false;
};

struct PollPayload {
	SunshineServiceState svc = SunshineServiceState::Unknown;
	ApiPollResult poll;
	std::string ip;
	bool isWifi = false;
	std::string adapterName;
};

enum class Card2Mode {
	Waiting = 0,
	Login,
	Pin,
	Stopped,
	NotInstalled,
	Checking,
};

// Shared across detached worker threads so closing Sender while a WinHTTP request is in flight
// can never touch destroyed globals or post to a destroyed HWND.
struct WorkerBridge {
	std::mutex mutex;
	HWND hwnd = nullptr;
	bool alive = true;
	SunshineCredentials creds;
	std::string preferredLanIp;

	bool post(UINT msg, WPARAM wp, LPARAM lp)
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!alive || !hwnd) {
			return false;
		}
		return PostMessageW(hwnd, msg, wp, lp) != FALSE;
	}
};

struct AppState {
	HINSTANCE hInst = nullptr;
	HWND hwnd = nullptr;
	int dpi = 96;

	HFONT fontTitle = nullptr;
	HFONT fontSection = nullptr;
	HFONT fontBody = nullptr;
	HFONT fontSmall = nullptr;
	HFONT fontPin = nullptr;
	HBRUSH brushBg = nullptr;
	HBRUSH brushCard = nullptr;
	HBRUSH brushInput = nullptr;

	// Controls
	HWND btnCopyIp = nullptr;
	HWND btnRestartSvc = nullptr;
	HWND chkAutoOpt = nullptr;
	HWND btnOptimize = nullptr;
	HWND btnAdvanced = nullptr;
	HWND editPin = nullptr;
	HWND editDevName = nullptr;
	HWND btnPair = nullptr;
	HWND btnCancelPair = nullptr;
	HWND editUser = nullptr;
	HWND editPass = nullptr;
	HWND btnLogin = nullptr;
	HWND btnResetLogin = nullptr;
	HWND listClients = nullptr;
	HWND btnUnpair = nullptr;
	HWND btnRefresh = nullptr;
	HWND btnWebUiLogin = nullptr;
	HWND btnWebUi = nullptr;
	HWND btnUpdates = nullptr;

	// Frame rectangles for custom-bordered edits & listbox (updated in layoutControls)
	RECT rcFramePin = {};
	RECT rcFrameDevName = {};
	RECT rcFrameUser = {};
	RECT rcFramePass = {};
	RECT rcFrameList = {};
	RECT rcFeedback = {};

	HWND hoveredBtn = nullptr;
	HWND focusedEdit = nullptr;

	// Live data
	std::string pcName;
	std::string lanIp;
	std::string lanAdapterName;
	GpuInfo gpu;
	SenderSettings settings;
	bool autoOptimizedThisRun = false;
	bool hasPolled = false;

	SunshineServiceState svcState = SunshineServiceState::Unknown;
	ApiPollResult lastPoll;
	Card2Mode lastCard2Mode = Card2Mode::Checking;
	std::vector<std::string> cachedClientLabels;
	std::vector<std::string> cachedClientUuids;
	std::string lastAnnouncedPairingId;
	std::string activePairingId;
	std::string activePairingAddress;
	std::string feedbackText;
	bool feedbackIsError = false;
	bool feedbackIsSuccess = false;
	bool busyAction = false;
	bool checkingUpdates = false;
	int modalDepth = 0;
	bool pendingUpdateDialog = false;
	moonlight_obs::ReleaseInfo pendingUpdateRelease;
	bool pendingUpdateFromStartup = false;

	std::shared_ptr<WorkerBridge> bridge = std::make_shared<WorkerBridge>();

	std::atomic<bool> stopPolling{false};
	std::mutex pollCvMutex;
	std::condition_variable pollCv;
	bool pollNowRequested = false;
	std::thread pollThread;

	int sc(int px) const { return MulDiv(px, dpi, 96); }
};

AppState g_app;

struct ModalScope {
	ModalScope() { ++g_app.modalDepth; }
	~ModalScope()
	{
		if (g_app.modalDepth > 0) {
			--g_app.modalDepth;
		}
		if (g_app.modalDepth == 0 && g_app.pendingUpdateDialog && g_app.hwnd && IsWindow(g_app.hwnd)) {
			PostMessageW(g_app.hwnd, WM_APP_DRAIN_PENDING_UPDATE, 0, 0);
		}
	}
};

WNDPROC g_origBtnProc = nullptr;
WNDPROC g_origEditProc = nullptr;

int measureFontHeight(HWND hwnd, HFONT font)
{
	HDC hdc = GetDC(hwnd);
	HGDIOBJ old = SelectObject(hdc, font);
	TEXTMETRICW tm = {};
	GetTextMetricsW(hdc, &tm);
	SelectObject(hdc, old);
	ReleaseDC(hwnd, hdc);
	return std::max(12, static_cast<int>(tm.tmHeight));
}

void positionEditInFrame(HWND edit, const RECT &frame, HFONT font)
{
	int padX = g_app.sc(8);
	int textH = measureFontHeight(g_app.hwnd, font);
	int frameH = frame.bottom - frame.top;
	int insetY = std::max(g_app.sc(2), (frameH - textH) / 2);
	int editH = std::max(textH, frameH - insetY * 2);
	SetWindowPos(edit, nullptr, static_cast<int>(frame.left) + padX, static_cast<int>(frame.top) + insetY,
		     std::max<int>(10, static_cast<int>(frame.right - frame.left) - padX * 2), editH,
		     SWP_NOZORDER | SWP_NOACTIVATE);
}

Card2Mode computeCard2Mode()
{
	if (!g_app.hasPolled) {
		return Card2Mode::Checking;
	}
	if (g_app.lastPoll.reachable) {
		if (g_app.lastPoll.authRequired) {
			return Card2Mode::Login;
		}
		if (!g_app.lastPoll.pendingPairings.empty()) {
			return Card2Mode::Pin;
		}
		return Card2Mode::Waiting;
	}
	if (g_app.svcState == SunshineServiceState::NotInstalled) {
		return Card2Mode::NotInstalled;
	}
	if (g_app.svcState == SunshineServiceState::Stopped || g_app.svcState == SunshineServiceState::Unknown) {
		return Card2Mode::Stopped;
	}
	return Card2Mode::Checking;
}

LRESULT CALLBACK DarkBtnSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_MOUSEMOVE) {
		if (g_app.hoveredBtn != hwnd) {
			g_app.hoveredBtn = hwnd;
			TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
			TrackMouseEvent(&tme);
			InvalidateRect(hwnd, nullptr, FALSE);
		}
	} else if (msg == WM_MOUSELEAVE) {
		if (g_app.hoveredBtn == hwnd) {
			g_app.hoveredBtn = nullptr;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
	} else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
		InvalidateRect(hwnd, nullptr, FALSE);
	}
	return CallWindowProcW(g_origBtnProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK EnterSubmitEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_GETDLGCODE && wp == VK_RETURN) {
		return DLGC_WANTMESSAGE;
	}
	if (msg == WM_CHAR && wp == L'\r') {
		return 0;
	}
	if (msg == WM_KEYDOWN && wp == VK_RETURN) {
		int id = GetDlgCtrlID(hwnd);
		if (id == IDC_EDIT_PIN || id == IDC_EDIT_DEVNAME) {
			PostMessageW(g_app.hwnd, WM_COMMAND, MAKEWPARAM(IDC_BTN_PAIR, BN_CLICKED),
				     reinterpret_cast<LPARAM>(g_app.btnPair));
			return 0;
		}
		if (id == IDC_EDIT_USER || id == IDC_EDIT_PASS) {
			PostMessageW(g_app.hwnd, WM_COMMAND, MAKEWPARAM(IDC_BTN_LOGIN, BN_CLICKED),
				     reinterpret_cast<LPARAM>(g_app.btnLogin));
			return 0;
		}
	}
	return CallWindowProcW(g_origEditProc, hwnd, msg, wp, lp);
}

void triggerImmediatePoll()
{
	{
		std::lock_guard<std::mutex> lock(g_app.pollCvMutex);
		g_app.pollNowRequested = true;
	}
	g_app.pollCv.notify_all();
}

void setFeedback(const std::string &msg, bool isError, bool isSuccess, bool autoClear = true)
{
	g_app.feedbackText = msg;
	g_app.feedbackIsError = isError;
	g_app.feedbackIsSuccess = isSuccess;
	if (g_app.hwnd) {
		KillTimer(g_app.hwnd, IDT_FEEDBACK_CLEAR);
		if (!msg.empty() && !isError && autoClear) {
			SetTimer(g_app.hwnd, IDT_FEEDBACK_CLEAR, 5000, nullptr);
		}
		InvalidateRect(g_app.hwnd, &g_app.rcFeedback, FALSE);
	}
}

void clearFeedback()
{
	if (g_app.feedbackText.empty()) {
		return;
	}
	g_app.feedbackText.clear();
	g_app.feedbackIsError = false;
	g_app.feedbackIsSuccess = false;
	if (g_app.hwnd) {
		KillTimer(g_app.hwnd, IDT_FEEDBACK_CLEAR);
		InvalidateRect(g_app.hwnd, &g_app.rcFeedback, FALSE);
	}
}

void drawCustomCheckbox(const DRAWITEMSTRUCT *dis, bool checked, COLORREF parentBg = kColCard)
{
	RECT rc = dis->rcItem;
	HBRUSH bgBr = CreateSolidBrush(parentBg);
	FillRect(dis->hDC, &rc, bgBr);
	DeleteObject(bgBr);

	int boxSz = g_app.sc(16);
	int top = rc.top + ((rc.bottom - rc.top) - boxSz) / 2;
	RECT box = {rc.left + g_app.sc(1), top, rc.left + g_app.sc(1) + boxSz, top + boxSz};
	bool hover = (g_app.hoveredBtn == dis->hwndItem);
	bool focused = (dis->itemState & ODS_FOCUS) != 0;

	drawRoundedRect(dis->hDC, box, g_app.sc(4), checked ? kColCheckFill : kColInputBg,
			focused ? kColFocusBorder : (checked ? kColCheckBorder : (hover ? kColMuted : kColInputBorder)),
			1);

	if (checked) {
		Gdiplus::Graphics g(dis->hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		Gdiplus::Pen ckPen(toGpColor(kColText), std::max(1.6f, static_cast<float>(g_app.sc(2))));
		ckPen.SetStartCap(Gdiplus::LineCapRound);
		ckPen.SetEndCap(Gdiplus::LineCapRound);
		ckPen.SetLineJoin(Gdiplus::LineJoinRound);
		Gdiplus::PointF pts[3] = {
			{static_cast<float>(box.left) + boxSz * 0.22f, static_cast<float>(box.top) + boxSz * 0.52f},
			{static_cast<float>(box.left) + boxSz * 0.43f, static_cast<float>(box.top) + boxSz * 0.74f},
			{static_cast<float>(box.left) + boxSz * 0.78f, static_cast<float>(box.top) + boxSz * 0.28f},
		};
		g.DrawLines(&ckPen, pts, 3);
	}

	wchar_t text[128] = {};
	GetWindowTextW(dis->hwndItem, text, 128);
	SetBkMode(dis->hDC, TRANSPARENT);
	SetTextColor(dis->hDC, hover ? RGB(255, 255, 255) : kColText);
	HGDIOBJ oldFont = SelectObject(dis->hDC, g_app.fontBody);
	RECT txtRc = {box.right + g_app.sc(8), rc.top, rc.right - g_app.sc(2), rc.bottom};
	DrawTextW(dis->hDC, text, -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	SelectObject(dis->hDC, oldFont);

	if (focused) {
		RECT focusRc = {rc.left, rc.top + g_app.sc(1), rc.right, rc.bottom - g_app.sc(1)};
		Gdiplus::Graphics g(dis->hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		Gdiplus::GraphicsPath path;
		gpAddRoundRect(path, static_cast<float>(focusRc.left) + 0.5f, static_cast<float>(focusRc.top) + 0.5f,
			       static_cast<float>(focusRc.right - focusRc.left) - 1.0f,
			       static_cast<float>(focusRc.bottom - focusRc.top) - 1.0f, static_cast<float>(g_app.sc(5)));
		Gdiplus::Pen fp(toGpColor(kColFocusBorder), 1.0f);
		g.DrawPath(&fp, &path);
	}
}

void drawOwnerButton(const DRAWITEMSTRUCT *dis, COLORREF parentBg = kColCard)
{
	int id = static_cast<int>(dis->CtlID);
	if (id == IDC_CHK_AUTO_OPT) {
		drawCustomCheckbox(dis, g_app.settings.autoOptimize);
		return;
	}

	bool isPrimary = (id == IDC_BTN_PAIR || id == IDC_BTN_LOGIN || id == IDC_ADV_BTN_APPLY ||
			  id == IDC_UPD_BTN_INSTALL || id == IDC_LOGIN_BTN_UPDATE);
	bool isDisabled = (dis->itemState & ODS_DISABLED) != 0;
	bool isHover = (g_app.hoveredBtn == dis->hwndItem) && !isDisabled;
	bool isPressed = (dis->itemState & ODS_SELECTED) != 0;
	bool isFocused = (dis->itemState & ODS_FOCUS) != 0;

	COLORREF bg = isPrimary ? (isHover || isPressed ? kColPrimaryHover : kColPrimaryBg)
				: (isHover || isPressed ? kColBtnHover : kColBtnBg);
	COLORREF border = isFocused ? kColFocusBorder : (isPrimary ? kColPrimaryBorder : kColBtnBorder);
	COLORREF fg = kColText;
	if (isDisabled) {
		bg = RGB(29, 32, 40);
		border = RGB(42, 46, 56);
		fg = RGB(102, 108, 122);
	}

	RECT rc = dis->rcItem;
	COLORREF outerCol = (id == IDC_BTN_WEBUI || id == IDC_BTN_WEBUI_LOGIN || id == IDC_BTN_UPDATES) ? kColBg : parentBg;
	HBRUSH outer = CreateSolidBrush(outerCol);
	FillRect(dis->hDC, &rc, outer);
	DeleteObject(outer);

	drawRoundedRect(dis->hDC, rc, g_app.sc(6), bg, border, 1);

	wchar_t text[128] = {};
	GetWindowTextW(dis->hwndItem, text, 128);
	SetBkMode(dis->hDC, TRANSPARENT);
	SetTextColor(dis->hDC, fg);
	HGDIOBJ oldFont = SelectObject(dis->hDC, g_app.fontBody);
	RECT txtRc = {rc.left + g_app.sc(6), rc.top, rc.right - g_app.sc(6), rc.bottom};
	DrawTextW(dis->hDC, text, -1, &txtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	SelectObject(dis->hDC, oldFont);
}

void drawOwnerListItem(const DRAWITEMSTRUCT *dis)
{
	if (!dis)
		return;

	RECT rc = dis->rcItem;
	bool selected = (dis->itemState & ODS_SELECTED) != 0;
	bool focused = (dis->itemState & ODS_FOCUS) != 0;

	COLORREF bg = selected ? kColBtnHover : kColInputBg;
	HBRUSH br = CreateSolidBrush(bg);
	FillRect(dis->hDC, &rc, br);
	DeleteObject(br);

	if (dis->itemID == static_cast<UINT>(-1)) {
		return;
	}

	LRESULT len = SendMessageW(dis->hwndItem, LB_GETTEXTLEN, dis->itemID, 0);
	if (len > 0 && len < 1024) {
		std::wstring text(static_cast<size_t>(len) + 1, L'\0');
		SendMessageW(dis->hwndItem, LB_GETTEXT, dis->itemID, reinterpret_cast<LPARAM>(text.data()));
		text.resize(static_cast<size_t>(len));

		SetBkMode(dis->hDC, TRANSPARENT);
		SetTextColor(dis->hDC, selected ? RGB(255, 255, 255) : kColText);
		HGDIOBJ oldFont = SelectObject(dis->hDC, g_app.fontBody);
		RECT txtRc = {rc.left + g_app.sc(10), rc.top, rc.right - g_app.sc(8), rc.bottom};
		DrawTextW(dis->hDC, text.c_str(), -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
		SelectObject(dis->hDC, oldFont);
	}

	if (focused && selected) {
		HPEN fp = CreatePen(PS_SOLID, 1, kColFocusBorder);
		HGDIOBJ oldP = SelectObject(dis->hDC, fp);
		HGDIOBJ oldB = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
		Rectangle(dis->hDC, rc.left, rc.top, rc.right, rc.bottom);
		SelectObject(dis->hDC, oldB);
		SelectObject(dis->hDC, oldP);
		DeleteObject(fp);
	}
}

void updateUnpairButtonState()
{
	int sel = static_cast<int>(SendMessageW(g_app.listClients, LB_GETCURSEL, 0, 0));
	bool hasSel = (sel != LB_ERR && sel >= 0 && sel < static_cast<int>(g_app.cachedClientUuids.size()));
	EnableWindow(g_app.btnUnpair, hasSel && !g_app.busyAction);
}

void updateControlsVisibility(bool forceFullRepaint = false)
{
	Card2Mode newMode = computeCard2Mode();
	bool modeChanged = (newMode != g_app.lastCard2Mode);
	g_app.lastCard2Mode = newMode;

	bool showLogin = (newMode == Card2Mode::Login);
	bool showPin = (newMode == Card2Mode::Pin);

	// Prevent focus from getting trapped on a control we are about to hide
	HWND curFocus = GetFocus();
	bool hidingFocused = (!showLogin && (curFocus == g_app.editUser || curFocus == g_app.editPass ||
					     curFocus == g_app.btnLogin || curFocus == g_app.btnResetLogin)) ||
			     (!showPin && (curFocus == g_app.editPin || curFocus == g_app.editDevName ||
					   curFocus == g_app.btnPair || curFocus == g_app.btnCancelPair));

	ShowWindow(g_app.editUser, showLogin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.editPass, showLogin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.btnLogin, showLogin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.btnResetLogin, showLogin ? SW_SHOW : SW_HIDE);

	ShowWindow(g_app.editPin, showPin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.editDevName, showPin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.btnPair, showPin ? SW_SHOW : SW_HIDE);
	ShowWindow(g_app.btnCancelPair, showPin ? SW_SHOW : SW_HIDE);

	if (modeChanged) {
		if (showPin) {
			SetFocus(g_app.editPin);
		} else if (showLogin) {
			SetFocus(g_app.editUser);
		} else if (hidingFocused) {
			SetFocus(g_app.btnOptimize);
		}
	} else if (hidingFocused) {
		SetFocus(g_app.btnOptimize);
	}

	EnableWindow(g_app.btnPair, showPin && !g_app.busyAction);
	EnableWindow(g_app.btnCancelPair, showPin && !g_app.busyAction);
	EnableWindow(g_app.btnLogin, showLogin && !g_app.busyAction);
	EnableWindow(g_app.btnResetLogin, showLogin && !g_app.busyAction);
	EnableWindow(g_app.btnOptimize, !g_app.busyAction && !showLogin);
	EnableWindow(g_app.btnAdvanced, !g_app.busyAction);
	EnableWindow(g_app.btnRestartSvc, !g_app.busyAction);
	EnableWindow(g_app.btnUpdates, !g_app.checkingUpdates);

	// Build expected paired client labels & UUIDs safely (preserve selection by cached UUID, never by new index!)
	std::vector<std::string> nextLabels;
	std::vector<std::string> nextUuids;
	nextLabels.reserve(g_app.lastPoll.pairedClients.size());
	nextUuids.reserve(g_app.lastPoll.pairedClients.size());
	for (const auto &c : g_app.lastPoll.pairedClients) {
		std::string label = c.name.empty() ? ("OBS Studio (" + c.uuid.substr(0, 8) + ")") : c.name;
		nextLabels.push_back(std::move(label));
		nextUuids.push_back(c.uuid);
	}

	if (nextLabels != g_app.cachedClientLabels || nextUuids != g_app.cachedClientUuids) {
		int selIdx = static_cast<int>(SendMessageW(g_app.listClients, LB_GETCURSEL, 0, 0));
		std::string selUuid;
		if (selIdx >= 0 && selIdx < static_cast<int>(g_app.cachedClientUuids.size())) {
			selUuid = g_app.cachedClientUuids[static_cast<size_t>(selIdx)];
		}

		SendMessageW(g_app.listClients, LB_RESETCONTENT, 0, 0);
		int restoreIdx = -1;
		for (size_t i = 0; i < nextLabels.size(); ++i) {
			SendMessageW(g_app.listClients, LB_ADDSTRING, 0,
				     reinterpret_cast<LPARAM>(utf8ToWide(nextLabels[i]).c_str()));
			if (!selUuid.empty() && nextUuids[i] == selUuid) {
				restoreIdx = static_cast<int>(i);
			}
		}
		if (restoreIdx >= 0) {
			SendMessageW(g_app.listClients, LB_SETCURSEL, static_cast<WPARAM>(restoreIdx), 0);
		}
		g_app.cachedClientLabels = std::move(nextLabels);
		g_app.cachedClientUuids = std::move(nextUuids);
		forceFullRepaint = true;
	}

	// Hide native empty listbox so our clean "No Streaming PCs paired yet." placeholder paints cleanly
	ShowWindow(g_app.listClients, g_app.cachedClientLabels.empty() ? SW_HIDE : SW_SHOW);
	updateUnpairButtonState();

	std::wstring svcBtnTxt =
		(g_app.svcState == SunshineServiceState::Running) ? trW(StrId::BtnRestartSunshine) : trW(StrId::BtnStartSunshine);
	wchar_t curBtnTxt[128] = {};
	GetWindowTextW(g_app.btnRestartSvc, curBtnTxt, 128);
	if (svcBtnTxt != curBtnTxt) {
		SetWindowTextW(g_app.btnRestartSvc, svcBtnTxt.c_str());
		InvalidateRect(g_app.btnRestartSvc, nullptr, FALSE);
	}

	if (forceFullRepaint || modeChanged) {
		InvalidateRect(g_app.hwnd, nullptr, FALSE);
	}
}

void runOptimizeAsync(const std::string &presetId, const std::string &statusText)
{
	if (g_app.busyAction)
		return;
	g_app.busyAction = true;
	setFeedback(statusText, false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}
	GpuInfo gpuCopy = g_app.gpu;

	std::thread([bridge, credsCopy, gpuCopy, presetId]() {
		std::string summary, err;
		bool ok = SunshineApi::applyOptimalSettings(credsCopy, gpuCopy, presetId, true, summary, err);
		std::string localizedSummary =
			trFmt(StrId::MsgOptimizedSummary, gpuCopy.name, SunshineApi::describeOptimalPreset(gpuCopy, presetId));
		auto *res = new ActionMessage{ok, ok ? localizedSummary : err, ok, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void runApplyMonitorAsync(const std::string &outputName, const std::string &statusText)
{
	if (g_app.busyAction)
		return;
	g_app.busyAction = true;
	setFeedback(statusText, false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}

	std::thread([bridge, credsCopy, outputName]() {
		std::string err;
		bool ok = SunshineApi::applyOutputName(credsCopy, outputName, true, err);
		auto *res = new ActionMessage{ok, ok ? tr(StrId::MsgMonitorApplied) : err, false, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void runOptimizeAndMonitorAsync(const std::string &presetId, const std::string &outputName,
				const std::string &statusText)
{
	if (g_app.busyAction)
		return;
	g_app.busyAction = true;
	setFeedback(statusText, false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}
	GpuInfo gpuCopy = g_app.gpu;

	std::thread([bridge, credsCopy, gpuCopy, presetId, outputName]() {
		std::string monErr;
		SunshineApi::applyOutputName(credsCopy, outputName, false, monErr);
		std::string summary, err;
		bool ok = SunshineApi::applyOptimalSettings(credsCopy, gpuCopy, presetId, true, summary, err);
		std::string localizedSummary =
			trFmt(StrId::MsgOptimizedSummary, gpuCopy.name, SunshineApi::describeOptimalPreset(gpuCopy, presetId));
		auto *res = new ActionMessage{ok, ok ? localizedSummary : err, ok, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

// --- Advanced Encoder Tuning Modal Dialog ---

enum class AdvDropdownKind {
	None = 0,
	Preset,
	Monitor,
	Nic,
};

struct NicDropdownOption {
	std::string ip;
	std::string label;
};

struct MonitorDropdownOption {
	std::string outputId;
	std::string label;
};

struct AdvDialogState {
	HWND hwnd = nullptr;
	HWND btnPreset = nullptr;
	HWND btnMonitor = nullptr;
	HWND btnNic = nullptr;
	HWND popupList = nullptr;
	HWND chkStartupUpdates = nullptr;
	HWND btnApply = nullptr;
	HWND btnCancel = nullptr;
	std::vector<EncoderPresetOption> options;
	int selectedIndex = 0;
	std::vector<MonitorDropdownOption> monitorOptions;
	int selectedMonitorIndex = 0;
	std::string initialOutputName;
	std::vector<NicDropdownOption> nicOptions;
	int selectedNicIndex = 0;
	AdvDropdownKind activePopupKind = AdvDropdownKind::None;
	AdvDropdownKind lastClosedPopupKind = AdvDropdownKind::None;
	bool checkUpdatesOnStartup = true;
	int popupHoverIndex = -1;
	ULONGLONG popupClosedTick = 0;
	std::wstring monitorHintText;
	RECT rcMonitorHint = {};
	int nicLblTop = 0;
	int nicBtnTop = 0;
	std::wstring nicHintText;
	RECT rcNicHint = {};
	std::wstring noteHeader;
	std::wstring noteBody;
	RECT rcNoteCard = {};
	bool accepted = false;
	bool done = false;
};

AdvDialogState g_adv;

void closePresetPopup()
{
	if (g_adv.popupList && IsWindow(g_adv.popupList)) {
		HWND pop = g_adv.popupList;
		g_adv.popupList = nullptr;
		g_adv.lastClosedPopupKind = g_adv.activePopupKind;
		g_adv.activePopupKind = AdvDropdownKind::None;
		g_adv.popupHoverIndex = -1;
		g_adv.popupClosedTick = GetTickCount64();
		DestroyWindow(pop);
		if (g_adv.btnPreset) {
			InvalidateRect(g_adv.btnPreset, nullptr, FALSE);
		}
		if (g_adv.btnMonitor) {
			InvalidateRect(g_adv.btnMonitor, nullptr, FALSE);
		}
		if (g_adv.btnNic) {
			InvalidateRect(g_adv.btnNic, nullptr, FALSE);
		}
	}
}

void drawCustomDropdownButton(const DRAWITEMSTRUCT *dis, bool isOpen, const std::wstring &label)
{
	RECT rc = dis->rcItem;
	bool hover = (g_app.hoveredBtn == dis->hwndItem);
	bool pressed = (dis->itemState & ODS_SELECTED) != 0;
	bool focused = (dis->itemState & ODS_FOCUS) != 0;

	HBRUSH outerBr = CreateSolidBrush(kColBg);
	FillRect(dis->hDC, &rc, outerBr);
	DeleteObject(outerBr);

	COLORREF fill = isOpen ? RGB(24, 28, 36) : (pressed ? RGB(22, 26, 34) : (hover ? RGB(21, 24, 31) : kColInputBg));
	COLORREF border = (isOpen || focused) ? kColFocusBorder : (hover ? RGB(74, 82, 102) : kColInputBorder);
	drawRoundedRect(dis->hDC, rc, g_app.sc(7), fill, border, 1);

	SetBkMode(dis->hDC, TRANSPARENT);
	HGDIOBJ oldF = SelectObject(dis->hDC, g_app.fontBody);
	SetTextColor(dis->hDC, kColText);
	RECT tr = {rc.left + g_app.sc(12), rc.top, rc.right - g_app.sc(34), rc.bottom};
	DrawTextW(dis->hDC, label.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	SelectObject(dis->hDC, oldF);

	// Smooth anti-aliased chevron on the right (flips up when dropdown is open)
	{
		Gdiplus::Graphics g(dis->hDC);
		g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		float cx = static_cast<float>(rc.right - g_app.sc(18));
		float cy = static_cast<float>(rc.top + (rc.bottom - rc.top) / 2);
		float halfW = static_cast<float>(g_app.sc(4));
		float halfH = static_cast<float>(g_app.sc(2));
		Gdiplus::Pen pen(toGpColor((hover || isOpen) ? kColText : kColMuted),
				 std::max(1.5f, static_cast<float>(g_app.sc(1)) * 1.4f));
		pen.SetStartCap(Gdiplus::LineCapRound);
		pen.SetEndCap(Gdiplus::LineCapRound);
		pen.SetLineJoin(Gdiplus::LineJoinRound);
		Gdiplus::PointF pts[3];
		if (isOpen) {
			pts[0] = {cx - halfW, cy + halfH};
			pts[1] = {cx, cy - halfH};
			pts[2] = {cx + halfW, cy + halfH};
		} else {
			pts[0] = {cx - halfW, cy - halfH};
			pts[1] = {cx, cy + halfH};
			pts[2] = {cx + halfW, cy - halfH};
		}
		g.DrawLines(&pen, pts, 3);
	}
}

LRESULT CALLBACK PresetPopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	const int pad = g_app.sc(5);
	const int rowH = g_app.sc(30);

	auto itemCount = []() -> size_t {
		if (g_adv.activePopupKind == AdvDropdownKind::Monitor)
			return g_adv.monitorOptions.size();
		if (g_adv.activePopupKind == AdvDropdownKind::Nic)
			return g_adv.nicOptions.size();
		return g_adv.options.size();
	};

	auto itemLabel = [](size_t idx) -> std::string {
		if (g_adv.activePopupKind == AdvDropdownKind::Monitor) {
			return (idx < g_adv.monitorOptions.size()) ? g_adv.monitorOptions[idx].label : std::string();
		}
		if (g_adv.activePopupKind == AdvDropdownKind::Nic) {
			return (idx < g_adv.nicOptions.size()) ? g_adv.nicOptions[idx].label : std::string();
		}
		return (idx < g_adv.options.size()) ? g_adv.options[idx].label : std::string();
	};

	auto selectedIdx = []() -> int {
		if (g_adv.activePopupKind == AdvDropdownKind::Monitor)
			return g_adv.selectedMonitorIndex;
		if (g_adv.activePopupKind == AdvDropdownKind::Nic)
			return g_adv.selectedNicIndex;
		return g_adv.selectedIndex;
	};

	auto anchorBtn = []() -> HWND {
		if (g_adv.activePopupKind == AdvDropdownKind::Monitor)
			return g_adv.btnMonitor;
		if (g_adv.activePopupKind == AdvDropdownKind::Nic)
			return g_adv.btnNic;
		return g_adv.btnPreset;
	};

	auto hitTest = [&](int y) -> int {
		int idx = (y - pad) / rowH;
		if (idx < 0 || static_cast<size_t>(idx) >= itemCount())
			return -1;
		return idx;
	};

	auto commitSelection = [&](int idx) {
		AdvDropdownKind kind = g_adv.activePopupKind;
		HWND btn = anchorBtn();
		if (idx >= 0 && static_cast<size_t>(idx) < itemCount()) {
			if (kind == AdvDropdownKind::Monitor) {
				g_adv.selectedMonitorIndex = idx;
			} else if (kind == AdvDropdownKind::Nic) {
				g_adv.selectedNicIndex = idx;
			} else {
				g_adv.selectedIndex = idx;
			}
		}
		closePresetPopup();
		if (g_adv.hwnd) {
			InvalidateRect(g_adv.hwnd, nullptr, FALSE);
		}
		if (btn) {
			InvalidateRect(btn, nullptr, FALSE);
			SetFocus(btn);
		}
	};

	switch (msg) {
	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT: {
		PAINTSTRUCT ps = {};
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT rc = {};
		GetClientRect(hwnd, &rc);

		HDC memDc = CreateCompatibleDC(hdc);
		HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
		HGDIOBJ oldBmp = SelectObject(memDc, bmp);

		HBRUSH bgBr = CreateSolidBrush(kColCard);
		FillRect(memDc, &rc, bgBr);
		DeleteObject(bgBr);

		// Crisp outer frame
		drawRoundedRect(memDc, rc, g_app.sc(8), kColCard, kColInputBorder, 1);

		SetBkMode(memDc, TRANSPARENT);
		HGDIOBJ oldFont = SelectObject(memDc, g_app.fontBody);

		const size_t count = itemCount();
		const int sel = selectedIdx();
		for (size_t i = 0; i < count; ++i) {
			int idx = static_cast<int>(i);
			RECT rowRc = {pad, pad + idx * rowH, rc.right - pad, pad + (idx + 1) * rowH};
			bool isSelected = (idx == sel);
			bool isHover = (idx == g_adv.popupHoverIndex);

			if (isHover || isSelected) {
				COLORREF pillCol = isHover ? RGB(44, 50, 64) : RGB(33, 38, 49);
				drawRoundedRect(memDc, rowRc, g_app.sc(6), pillCol, pillCol, 0);
			}

			SetTextColor(memDc, (isHover || isSelected) ? kColText : RGB(204, 210, 222));
			RECT tr = {rowRc.left + g_app.sc(10), rowRc.top, rowRc.right - g_app.sc(28), rowRc.bottom};
			std::wstring wlbl = utf8ToWide(itemLabel(i));
			DrawTextW(memDc, wlbl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

			if (isSelected) {
				Gdiplus::Graphics g(memDc);
				g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
				float cx = static_cast<float>(rowRc.right - g_app.sc(16));
				float cy = static_cast<float>(rowRc.top + rowH / 2);
				Gdiplus::Pen cp(toGpColor(kColGreen), std::max(1.6f, static_cast<float>(g_app.sc(2))));
				cp.SetStartCap(Gdiplus::LineCapRound);
				cp.SetEndCap(Gdiplus::LineCapRound);
				cp.SetLineJoin(Gdiplus::LineJoinRound);
				Gdiplus::PointF pts[3] = {
					{cx - g_app.sc(4), cy},
					{cx - g_app.sc(1), cy + g_app.sc(3)},
					{cx + g_app.sc(5), cy - g_app.sc(4)},
				};
				g.DrawLines(&cp, pts, 3);
			}
		}

		SelectObject(memDc, oldFont);
		BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
		SelectObject(memDc, oldBmp);
		DeleteObject(bmp);
		DeleteDC(memDc);
		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_MOUSEMOVE: {
		TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
		TrackMouseEvent(&tme);
		int y = static_cast<short>(HIWORD(lp));
		int hit = hitTest(y);
		if (hit != g_adv.popupHoverIndex) {
			g_adv.popupHoverIndex = hit;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		return 0;
	}

	case WM_MOUSELEAVE:
		if (g_adv.popupHoverIndex != -1) {
			g_adv.popupHoverIndex = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
		}
		return 0;

	case WM_LBUTTONUP: {
		int y = static_cast<short>(HIWORD(lp));
		int hit = hitTest(y);
		if (hit >= 0) {
			commitSelection(hit);
		} else {
			closePresetPopup();
		}
		return 0;
	}

	case WM_KEYDOWN: {
		int count = static_cast<int>(itemCount());
		int sel = selectedIdx();
		HWND btn = anchorBtn();
		if (wp == VK_ESCAPE) {
			closePresetPopup();
			if (btn)
				SetFocus(btn);
			return 0;
		}
		if (wp == VK_RETURN || wp == VK_SPACE) {
			int pick = (g_adv.popupHoverIndex >= 0) ? g_adv.popupHoverIndex : sel;
			commitSelection(pick);
			return 0;
		}
		if (wp == VK_DOWN && count > 0) {
			int cur = (g_adv.popupHoverIndex >= 0) ? g_adv.popupHoverIndex : sel;
			g_adv.popupHoverIndex = (cur + 1) % count;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		if (wp == VK_UP && count > 0) {
			int cur = (g_adv.popupHoverIndex >= 0) ? g_adv.popupHoverIndex : sel;
			g_adv.popupHoverIndex = (cur - 1 + count) % count;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		break;
	}

	case WM_ACTIVATE:
		if (LOWORD(wp) == WA_INACTIVE) {
			closePresetPopup();
		}
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void openAdvDropdownPopup(AdvDropdownKind kind)
{
	if (g_adv.popupList && IsWindow(g_adv.popupList)) {
		bool sameKind = (g_adv.activePopupKind == kind);
		closePresetPopup();
		if (sameKind) {
			return;
		}
	}
	// If clicking the same dropdown button just closed its popup via WA_INACTIVE, don't immediately reopen it
	if (g_adv.lastClosedPopupKind == kind && GetTickCount64() - g_adv.popupClosedTick < 150) {
		return;
	}

	HWND btn = (kind == AdvDropdownKind::Monitor)
			   ? g_adv.btnMonitor
			   : ((kind == AdvDropdownKind::Nic) ? g_adv.btnNic : g_adv.btnPreset);
	size_t count = (kind == AdvDropdownKind::Monitor)
			       ? g_adv.monitorOptions.size()
			       : ((kind == AdvDropdownKind::Nic) ? g_adv.nicOptions.size() : g_adv.options.size());
	int sel = (kind == AdvDropdownKind::Monitor)
			  ? g_adv.selectedMonitorIndex
			  : ((kind == AdvDropdownKind::Nic) ? g_adv.selectedNicIndex : g_adv.selectedIndex);
	if (!btn || count == 0) {
		return;
	}

	static bool popRegDone = false;
	if (!popRegDone) {
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.style = CS_DROPSHADOW;
		wc.lpfnWndProc = PresetPopupProc;
		wc.hInstance = g_app.hInst;
		wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
		wc.lpszClassName = L"MoonlightOBSPresetPopup";
		RegisterClassExW(&wc);
		popRegDone = true;
	}

	RECT btnRc = {};
	GetWindowRect(btn, &btnRc);
	int popW = btnRc.right - btnRc.left;
	int pad = g_app.sc(5);
	int rowH = g_app.sc(30);
	int popH = pad * 2 + static_cast<int>(count) * rowH;

	int x = btnRc.left;
	int y = btnRc.bottom + g_app.sc(4);

	// Keep popup cleanly inside monitor work area
	HMONITOR mon = MonitorFromRect(&btnRc, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = {sizeof(mi)};
	if (GetMonitorInfoW(mon, &mi)) {
		if (y + popH > mi.rcWork.bottom) {
			y = std::max(static_cast<int>(mi.rcWork.top), static_cast<int>(btnRc.top) - popH - g_app.sc(4));
		}
	}

	g_adv.activePopupKind = kind;
	g_adv.popupHoverIndex = sel;
	g_adv.popupList = CreateWindowExW(WS_EX_TOOLWINDOW, L"MoonlightOBSPresetPopup", nullptr,
					  WS_POPUP | WS_CLIPCHILDREN, x, y, popW, popH, g_adv.hwnd, nullptr,
					  g_app.hInst, nullptr);
	if (g_adv.popupList) {
		DWORD corner = 2; // DWMWCP_ROUND on Windows 11
		DwmSetWindowAttribute(g_adv.popupList, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
		COLORREF borderCol = kColInputBorder;
		DwmSetWindowAttribute(g_adv.popupList, DWMWA_BORDER_COLOR, &borderCol, sizeof(borderCol));
		ShowWindow(g_adv.popupList, SW_SHOW);
		UpdateWindow(g_adv.popupList);
		SetFocus(g_adv.popupList);
		InvalidateRect(btn, nullptr, FALSE);
	} else {
		g_adv.activePopupKind = AdvDropdownKind::None;
	}
}

void closeAdvDialog(HWND hwnd, bool accepted)
{
	closePresetPopup();
	g_adv.accepted = accepted;
	// Re-enable owner BEFORE DestroyWindow so focus returns cleanly to Sender without another app jumping in front
	if (g_app.hwnd) {
		EnableWindow(g_app.hwnd, TRUE);
	}
	DestroyWindow(hwnd);
}

LRESULT CALLBACK AdvDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE: {
		g_adv.hwnd = hwnd;
		BOOL dark = TRUE;
		DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

		RECT rc = {};
		GetClientRect(hwnd, &rc);
		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		auto mkOwner = [&](const wchar_t *txt, int id, DWORD extra, int x, int y, int bw, int bh) {
			HWND b = CreateWindowExW(0, L"BUTTON", txt,
						 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW | extra, x, y, bw,
						 bh, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
						 nullptr);
			SetWindowLongPtrW(b, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkBtnSubclassProc));
			return b;
		};

		g_adv.btnPreset = mkOwner(L"", IDC_ADV_COMBO_PRESET, 0, pad, g_app.sc(92), w, g_app.sc(36));
		g_adv.btnMonitor = mkOwner(L"", IDC_ADV_COMBO_MONITOR, 0, pad, g_app.sc(190), w, g_app.sc(36));
		g_adv.btnNic = mkOwner(L"", IDC_ADV_COMBO_NIC, 0, pad, g_adv.nicBtnTop, w, g_app.sc(36));

		g_adv.chkStartupUpdates = mkOwner(trW(StrId::AdvChkStartupUpdates).c_str(), IDC_ADV_CHK_STARTUP_UPDATES,
						  0, pad, g_adv.rcNoteCard.bottom + g_app.sc(12), w, g_app.sc(24));

		g_adv.btnCancel = mkOwner(trW(StrId::BtnCancel).c_str(), IDC_ADV_BTN_CANCEL, WS_GROUP,
					  pad + w - g_app.sc(380), rc.bottom - g_app.sc(46), g_app.sc(104), g_app.sc(30));
		g_adv.btnApply = mkOwner(trW(StrId::AdvBtnApply).c_str(), IDC_ADV_BTN_APPLY, 0,
					 pad + w - g_app.sc(268), rc.bottom - g_app.sc(46), g_app.sc(268), g_app.sc(30));
		return 0;
	}

	case WM_DRAWITEM: {
		auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
		if (dis && dis->CtlType == ODT_BUTTON) {
			if (static_cast<int>(dis->CtlID) == IDC_ADV_COMBO_PRESET) {
				std::wstring label;
				if (g_adv.selectedIndex >= 0 &&
				    static_cast<size_t>(g_adv.selectedIndex) < g_adv.options.size()) {
					label = utf8ToWide(g_adv.options[g_adv.selectedIndex].label);
				}
				bool isOpen = (g_adv.popupList != nullptr && IsWindow(g_adv.popupList) &&
					       g_adv.activePopupKind == AdvDropdownKind::Preset);
				drawCustomDropdownButton(dis, isOpen, label);
				return TRUE;
			}
			if (static_cast<int>(dis->CtlID) == IDC_ADV_COMBO_MONITOR) {
				std::wstring label;
				if (g_adv.selectedMonitorIndex >= 0 &&
				    static_cast<size_t>(g_adv.selectedMonitorIndex) < g_adv.monitorOptions.size()) {
					label = utf8ToWide(g_adv.monitorOptions[g_adv.selectedMonitorIndex].label);
				}
				bool isOpen = (g_adv.popupList != nullptr && IsWindow(g_adv.popupList) &&
					       g_adv.activePopupKind == AdvDropdownKind::Monitor);
				drawCustomDropdownButton(dis, isOpen, label);
				return TRUE;
			}
			if (static_cast<int>(dis->CtlID) == IDC_ADV_COMBO_NIC) {
				std::wstring label;
				if (g_adv.selectedNicIndex >= 0 &&
				    static_cast<size_t>(g_adv.selectedNicIndex) < g_adv.nicOptions.size()) {
					label = utf8ToWide(g_adv.nicOptions[g_adv.selectedNicIndex].label);
				}
				bool isOpen = (g_adv.popupList != nullptr && IsWindow(g_adv.popupList) &&
					       g_adv.activePopupKind == AdvDropdownKind::Nic);
				drawCustomDropdownButton(dis, isOpen, label);
				return TRUE;
			}
			if (static_cast<int>(dis->CtlID) == IDC_ADV_CHK_STARTUP_UPDATES) {
				drawCustomCheckbox(dis, g_adv.checkUpdatesOnStartup, kColBg);
				return TRUE;
			}
			drawOwnerButton(dis, kColBg);
			return TRUE;
		}
		break;
	}

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT: {
		PAINTSTRUCT ps = {};
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT rc = {};
		GetClientRect(hwnd, &rc);

		HDC memDc = CreateCompatibleDC(hdc);
		HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
		HGDIOBJ oldBmp = SelectObject(memDc, bmp);

		FillRect(memDc, &rc, g_app.brushBg);
		SetBkMode(memDc, TRANSPARENT);

		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		HGDIOBJ oldFont = SelectObject(memDc, g_app.fontTitle);
		SetTextColor(memDc, kColText);
		RECT hdr = {pad, g_app.sc(14), pad + w, g_app.sc(40)};
		DrawTextW(memDc, trW(StrId::AdvHeader).c_str(), -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		std::wstring gpuTxt = trFmtW(StrId::AdvDetectedGpu, g_app.gpu.name);
		RECT gpuRc = {pad, g_app.sc(42), pad + w, g_app.sc(60)};
		DrawTextW(memDc, gpuTxt.c_str(), -1, &gpuRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColText);
		RECT lblRc = {pad, g_app.sc(68), pad + w, g_app.sc(88)};
		DrawTextW(memDc, trW(StrId::AdvPresetLabel).c_str(), -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		// Selected preset summary line under the dropdown
		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		std::wstring detailTxt;
		if (g_adv.selectedIndex >= 0 && static_cast<size_t>(g_adv.selectedIndex) < g_adv.options.size()) {
			detailTxt = utf8ToWide(g_adv.options[g_adv.selectedIndex].detail);
		}
		RECT detRc = {pad, g_app.sc(134), pad + w, g_app.sc(154)};
		DrawTextW(memDc, detailTxt.c_str(), -1, &detRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColText);
		RECT monLblRc = {pad, g_app.sc(166), pad + w, g_app.sc(186)};
		DrawTextW(memDc, trW(StrId::AdvMonitorLabel).c_str(), -1, &monLblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		DrawTextW(memDc, g_adv.monitorHintText.c_str(), -1, &g_adv.rcMonitorHint, DT_LEFT | DT_WORDBREAK);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColText);
		RECT nicLblRc = {pad, g_adv.nicLblTop, pad + w, g_adv.nicLblTop + g_app.sc(20)};
		DrawTextW(memDc, trW(StrId::AdvNicLabel).c_str(), -1, &nicLblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		DrawTextW(memDc, g_adv.nicHintText.c_str(), -1, &g_adv.rcNicHint, DT_LEFT | DT_WORDBREAK);

		// Honest Gaming Performance Note Card (dynamically measured height)
		RECT noteCard = g_adv.rcNoteCard;
		drawRoundedRect(memDc, noteCard, g_app.sc(8), kColNoteBg, kColCardBorder, 1);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColGreen);
		RECT nHdr = {noteCard.left + g_app.sc(14), noteCard.top + g_app.sc(10), noteCard.right - g_app.sc(14),
			     noteCard.top + g_app.sc(30)};
		DrawTextW(memDc, g_adv.noteHeader.c_str(), -1, &nHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT nBody = {noteCard.left + g_app.sc(14), noteCard.top + g_app.sc(34), noteCard.right - g_app.sc(14),
			      noteCard.bottom - g_app.sc(10)};
		DrawTextW(memDc, g_adv.noteBody.c_str(), -1, &nBody, DT_LEFT | DT_WORDBREAK);

		SelectObject(memDc, oldFont);

		BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
		SelectObject(memDc, oldBmp);
		DeleteObject(bmp);
		DeleteDC(memDc);

		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_COMMAND: {
		int id = LOWORD(wp);
		if (id == IDOK) {
			closeAdvDialog(hwnd, true);
			return 0;
		}
		if (id == IDCANCEL) {
			if (g_adv.popupList) {
				closePresetPopup();
				return 0;
			}
			closeAdvDialog(hwnd, false);
			return 0;
		}
		if (HIWORD(wp) == BN_CLICKED) {
			if (id == IDC_ADV_COMBO_PRESET) {
				openAdvDropdownPopup(AdvDropdownKind::Preset);
			} else if (id == IDC_ADV_COMBO_MONITOR) {
				openAdvDropdownPopup(AdvDropdownKind::Monitor);
			} else if (id == IDC_ADV_COMBO_NIC) {
				openAdvDropdownPopup(AdvDropdownKind::Nic);
			} else if (id == IDC_ADV_CHK_STARTUP_UPDATES) {
				g_adv.checkUpdatesOnStartup = !g_adv.checkUpdatesOnStartup;
				InvalidateRect(g_adv.chkStartupUpdates, nullptr, FALSE);
			} else if (id == IDC_ADV_BTN_APPLY) {
				closeAdvDialog(hwnd, true);
			} else if (id == IDC_ADV_BTN_CANCEL) {
				closeAdvDialog(hwnd, false);
			}
		}
		return 0;
	}

	case WM_CLOSE:
		closeAdvDialog(hwnd, false);
		return 0;

	case WM_DESTROY:
		closePresetPopup();
		g_adv.done = true;
		g_adv.hwnd = nullptr;
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void showAdvancedDialog()
{
	static bool regDone = false;
	if (!regDone) {
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = AdvDlgProc;
		wc.hInstance = g_app.hInst;
		wc.hIcon = LoadIconW(g_app.hInst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = L"MoonlightOBSAdvDlg";
		RegisterClassExW(&wc);
		regDone = true;
	}

	g_adv = AdvDialogState{};
	g_adv.checkUpdatesOnStartup = g_app.settings.checkUpdatesOnStartup;
	g_adv.options = SunshineApi::availablePresetsForGpu(g_app.gpu);
	const bool isNvidia = (g_app.gpu.vendor == GpuVendor::Nvidia);
	const bool isKnownHw = (g_app.gpu.vendor != GpuVendor::Unknown);
	for (auto &opt : g_adv.options) {
		localizePresetOption(opt.id, isNvidia, isKnownHw, opt.label, opt.detail);
	}
	g_adv.selectedIndex = 0;
	for (size_t i = 0; i < g_adv.options.size(); ++i) {
		if (g_adv.options[i].id == g_app.settings.encoderPreset) {
			g_adv.selectedIndex = static_cast<int>(i);
			break;
		}
	}

	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
		credsCopy = g_app.bridge->creds;
	}

	g_adv.initialOutputName = SunshineApi::getCurrentOutputName(credsCopy);
	g_adv.monitorOptions.push_back({"", tr(StrId::AdvMonitorAuto)});
	auto displays = SunshineApi::listDisplayOutputs(credsCopy);
	g_adv.selectedMonitorIndex = 0;
	const std::string primaryTag = tr(StrId::AdvMonitorPrimary);
	auto eqInsensitive = [](const std::string &a, const std::string &b) {
		if (a.size() != b.size())
			return false;
		for (size_t i = 0; i < a.size(); ++i) {
			if (std::tolower(static_cast<unsigned char>(a[i])) !=
			    std::tolower(static_cast<unsigned char>(b[i])))
				return false;
		}
		return true;
	};
	for (const auto &disp : displays) {
		std::string lbl = SunshineApi::formatDisplayOutputLabel(disp, primaryTag);
		g_adv.monitorOptions.push_back({disp.outputId, lbl});
		if (!g_adv.initialOutputName.empty() &&
		    (eqInsensitive(disp.outputId, g_adv.initialOutputName) ||
		     eqInsensitive("\\\\.\\" + disp.deviceName, g_adv.initialOutputName) ||
		     eqInsensitive(disp.deviceName, g_adv.initialOutputName))) {
			g_adv.selectedMonitorIndex = static_cast<int>(g_adv.monitorOptions.size()) - 1;
		}
	}
	if (!g_adv.initialOutputName.empty() && g_adv.selectedMonitorIndex == 0) {
		g_adv.monitorOptions.push_back({g_adv.initialOutputName, g_adv.initialOutputName});
		g_adv.selectedMonitorIndex = static_cast<int>(g_adv.monitorOptions.size()) - 1;
	}
	g_adv.monitorHintText = trW(StrId::AdvMonitorHint);

	g_adv.nicOptions.push_back({"", tr(StrId::AdvNicAuto)});
	auto nics = SunshineApi::listLanInterfaces();
	g_adv.selectedNicIndex = 0;
	for (const auto &nic : nics) {
		std::string label = nic.name.empty() ? nic.ip : (nic.ip + " - " + nic.name);
		g_adv.nicOptions.push_back({nic.ip, label});
		if (!g_app.settings.preferredLanIp.empty() && nic.ip == g_app.settings.preferredLanIp) {
			g_adv.selectedNicIndex = static_cast<int>(g_adv.nicOptions.size()) - 1;
		}
	}
	if (!g_app.settings.preferredLanIp.empty() && g_adv.selectedNicIndex == 0) {
		g_adv.nicOptions.push_back({g_app.settings.preferredLanIp, g_app.settings.preferredLanIp});
		g_adv.selectedNicIndex = static_cast<int>(g_adv.nicOptions.size()) - 1;
	}
	g_adv.nicHintText = trW(StrId::AdvNicHint);

	g_adv.noteHeader = trW(StrId::AdvNoteHeader);
	if (g_app.gpu.vendor == GpuVendor::Nvidia) {
		g_adv.noteBody = trW(StrId::AdvNoteBodyNvidia);
	} else {
		g_adv.noteBody = trW(StrId::AdvNoteBodyOther);
	}

	int w = g_app.sc(620);
	int pad = g_app.sc(20);
	int innerW = w - pad * 2;

	// Dynamically measure wrapped hint & note body heights so 125%/150% DPI never clips text
	int monHintH = g_app.sc(20);
	int nicHintH = g_app.sc(20);
	int noteBodyH = g_app.sc(64);
	{
		HDC hdc = GetDC(g_app.hwnd);
		HGDIOBJ oldF = SelectObject(hdc, g_app.fontSmall);
		RECT monCalc = {0, 0, innerW, 0};
		DrawTextW(hdc, g_adv.monitorHintText.c_str(), -1, &monCalc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
		monHintH = std::max(g_app.sc(16), static_cast<int>(monCalc.bottom - monCalc.top));

		RECT nicCalc = {0, 0, innerW, 0};
		DrawTextW(hdc, g_adv.nicHintText.c_str(), -1, &nicCalc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
		nicHintH = std::max(g_app.sc(16), static_cast<int>(nicCalc.bottom - nicCalc.top));

		RECT calc = {0, 0, innerW - g_app.sc(28), 0};
		DrawTextW(hdc, g_adv.noteBody.c_str(), -1, &calc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
		noteBodyH = std::max(g_app.sc(48), static_cast<int>(calc.bottom - calc.top));
		SelectObject(hdc, oldF);
		ReleaseDC(g_app.hwnd, hdc);
	}

	int monHintTop = g_app.sc(232);
	g_adv.rcMonitorHint = {pad, monHintTop, pad + innerW, monHintTop + monHintH};

	g_adv.nicLblTop = g_adv.rcMonitorHint.bottom + g_app.sc(12);
	g_adv.nicBtnTop = g_adv.nicLblTop + g_app.sc(24);
	int nicHintTop = g_adv.nicBtnTop + g_app.sc(42);
	g_adv.rcNicHint = {pad, nicHintTop, pad + innerW, nicHintTop + nicHintH};

	int noteTop = g_adv.rcNicHint.bottom + g_app.sc(12);
	int noteHeight = g_app.sc(34) + noteBodyH + g_app.sc(14);
	g_adv.rcNoteCard = {pad, noteTop, pad + innerW, noteTop + noteHeight};
	int h = noteTop + noteHeight + g_app.sc(96);

	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	RECT adj = {0, 0, w, h};
	AdjustWindowRectExForDpi(&adj, style, FALSE, WS_EX_DLGMODALFRAME, static_cast<UINT>(g_app.dpi));
	int totalW = adj.right - adj.left;
	int totalH = adj.bottom - adj.top;

	RECT parentRc = {};
	GetWindowRect(g_app.hwnd, &parentRc);
	int px = parentRc.left + ((parentRc.right - parentRc.left) - totalW) / 2;
	int py = parentRc.top + ((parentRc.bottom - parentRc.top) - totalH) / 2;

	ModalScope modalGuard;
	EnableWindow(g_app.hwnd, FALSE);
	HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MoonlightOBSAdvDlg", trW(StrId::AdvTitle).c_str(), style, px,
				   py, totalW, totalH, g_app.hwnd, nullptr, g_app.hInst, nullptr);
	if (!dlg) {
		EnableWindow(g_app.hwnd, TRUE);
		return;
	}
	ShowWindow(dlg, SW_SHOW);
	UpdateWindow(dlg);
	SetFocus(g_adv.btnApply);

	MSG msg = {};
	BOOL gm = 0;
	while (!g_adv.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
		if (!IsDialogMessageW(dlg, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	if (gm == 0) {
		PostQuitMessage(static_cast<int>(msg.wParam));
	}

	EnableWindow(g_app.hwnd, TRUE);
	SetForegroundWindow(g_app.hwnd);

	if (g_adv.accepted && g_adv.selectedIndex >= 0 &&
	    static_cast<size_t>(g_adv.selectedIndex) < g_adv.options.size()) {
		std::string oldPreset = g_app.settings.encoderPreset;
		std::string newPreset = g_adv.options[g_adv.selectedIndex].id;
		std::string newOutputName;
		if (g_adv.selectedMonitorIndex >= 0 &&
		    static_cast<size_t>(g_adv.selectedMonitorIndex) < g_adv.monitorOptions.size()) {
			newOutputName = g_adv.monitorOptions[g_adv.selectedMonitorIndex].outputId;
		}
		bool monitorChanged = (newOutputName != g_adv.initialOutputName);
		std::string oldPreferredIp = g_app.settings.preferredLanIp;
		std::string newPreferredIp;
		if (g_adv.selectedNicIndex >= 0 &&
		    static_cast<size_t>(g_adv.selectedNicIndex) < g_adv.nicOptions.size()) {
			newPreferredIp = g_adv.nicOptions[g_adv.selectedNicIndex].ip;
		}
		bool oldStartupUpdates = g_app.settings.checkUpdatesOnStartup;
		bool newStartupUpdates = g_adv.checkUpdatesOnStartup;
		g_app.settings.encoderPreset = newPreset;
		g_app.settings.preferredLanIp = newPreferredIp;
		g_app.settings.checkUpdatesOnStartup = newStartupUpdates;
		{
			std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
			g_app.bridge->preferredLanIp = newPreferredIp;
		}
		SunshineApi::saveSettings(g_app.settings);
		g_app.lanIp = SunshineApi::resolveSelectedLanIp(g_app.settings.preferredLanIp,
								&g_app.gpu.primaryIsWifi, &g_app.lanAdapterName);
		if (g_app.hwnd) {
			InvalidateRect(g_app.hwnd, nullptr, FALSE);
		}
		bool needReopt = SunshineApi::shouldReoptimizeAfterAdvancedSave(
			oldPreset, newPreset, oldStartupUpdates, newStartupUpdates, g_app.settings, g_app.gpu,
			(oldPreferredIp != newPreferredIp) || monitorChanged);
		if (needReopt && monitorChanged) {
			runOptimizeAndMonitorAsync(g_app.settings.encoderPreset, newOutputName,
						   tr(StrId::MsgApplyingEncoder));
		} else if (needReopt) {
			runOptimizeAsync(g_app.settings.encoderPreset, tr(StrId::MsgApplyingEncoder));
		} else if (monitorChanged) {
			runApplyMonitorAsync(newOutputName, tr(StrId::MsgApplyingMonitor));
		} else {
			setFeedback(tr(StrId::UpdSavedSettings), false, true);
		}
	}
}

// --- Sunshine Web UI Login Modal Dialog ---

struct WebLoginChangeResult {
	bool ok = false;
	SunshineCredentials newCreds;
	std::string error;
};

struct WebLoginDialogState {
	HWND hwnd = nullptr;
	HWND btnCopyUser = nullptr;
	HWND btnTogglePass = nullptr;
	HWND btnCopyPass = nullptr;
	HWND editNewUser = nullptr;
	HWND editNewPass = nullptr;
	HWND editConfirmPass = nullptr;
	HWND btnUpdate = nullptr;
	HWND btnOpenWebUi = nullptr;
	HWND btnClose = nullptr;
	HWND focusedEdit = nullptr;

	RECT rcCard1 = {};
	RECT rcUserBox = {};
	RECT rcPassBox = {};
	RECT rcCard2 = {};
	RECT rcFrameNewUser = {};
	RECT rcFrameNewPass = {};
	RECT rcFrameConfirmPass = {};
	RECT rcStatus = {};

	SunshineCredentials creds;
	bool showPassword = false;
	bool busy = false;
	bool done = false;
	std::wstring statusText;
	bool statusIsError = false;
	bool statusIsSuccess = false;
	std::shared_ptr<WorkerBridge> bridge;
};

WebLoginDialogState g_wlogin;

void closeWebLoginDialog(HWND hwnd)
{
	if (g_wlogin.bridge) {
		std::lock_guard<std::mutex> lock(g_wlogin.bridge->mutex);
		g_wlogin.bridge->alive = false;
		g_wlogin.bridge->hwnd = nullptr;
	}
	if (g_app.hwnd) {
		EnableWindow(g_app.hwnd, TRUE);
	}
	DestroyWindow(hwnd);
}

void setWebLoginStatus(const std::string &msg, bool isError, bool isSuccess)
{
	g_wlogin.statusText = utf8ToWide(msg);
	g_wlogin.statusIsError = isError;
	g_wlogin.statusIsSuccess = isSuccess;
	if (g_wlogin.hwnd) {
		InvalidateRect(g_wlogin.hwnd, &g_wlogin.rcStatus, FALSE);
	}
}

LRESULT CALLBACK WebLoginDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE: {
		g_wlogin.hwnd = hwnd;
		{
			std::lock_guard<std::mutex> lock(g_wlogin.bridge->mutex);
			g_wlogin.bridge->hwnd = hwnd;
			g_wlogin.bridge->alive = true;
		}
		BOOL dark = TRUE;
		DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

		RECT rc = {};
		GetClientRect(hwnd, &rc);
		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		g_wlogin.rcCard1 = {pad, g_app.sc(72), pad + w, g_app.sc(196)};
		g_wlogin.rcCard2 = {pad, g_app.sc(208), pad + w, g_app.sc(398)};
		g_wlogin.rcStatus = {pad, g_app.sc(406), pad + w, g_app.sc(426)};

		auto mkOwner = [&](const wchar_t *txt, int id, int x, int y, int bw, int bh) {
			HWND b = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x,
						 y, bw, bh, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
						 nullptr, nullptr);
			SetWindowLongPtrW(b, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkBtnSubclassProc));
			return b;
		};

		auto mkEdit = [&](const wchar_t *txt, const wchar_t *cue, int id, DWORD extra, const RECT &frame) {
			HWND ed = CreateWindowExW(0, L"EDIT", txt,
						  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra, 0, 0, 10,
						  10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
						  nullptr);
			SendMessageW(ed, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
			if (cue && cue[0] != L'\0') {
				SendMessageW(ed, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
			}
			// Position centered vertically inside frame
			HDC hdc = GetDC(hwnd);
			HGDIOBJ oldF = SelectObject(hdc, g_app.fontBody);
			TEXTMETRICW tm = {};
			GetTextMetricsW(hdc, &tm);
			SelectObject(hdc, oldF);
			ReleaseDC(hwnd, hdc);
			int textH = std::max(14, static_cast<int>(tm.tmHeight) + 2);
			int frameH = frame.bottom - frame.top;
			int ey = frame.top + std::max(2, (frameH - textH) / 2);
			int padX = g_app.sc(10);
			SetWindowPos(ed, nullptr, frame.left + padX, ey,
				     std::max(20, static_cast<int>(frame.right - frame.left) - padX * 2),
				     std::min(textH, frameH - 4), SWP_NOZORDER | SWP_NOACTIVATE);
			return ed;
		};

		int c1L = g_wlogin.rcCard1.left + g_app.sc(14);
		int c1R = g_wlogin.rcCard1.right - g_app.sc(14);
		int btnW = g_app.sc(72);
		int btnH = g_app.sc(28);
		int gap = g_app.sc(8);
		int valLeft = c1L + g_app.sc(84);

		g_wlogin.rcUserBox = {valLeft, g_wlogin.rcCard1.top + g_app.sc(42), c1R - btnW - gap,
				      g_wlogin.rcCard1.top + g_app.sc(70)};
		g_wlogin.rcPassBox = {valLeft, g_wlogin.rcCard1.top + g_app.sc(82), c1R - btnW * 2 - gap * 2,
				      g_wlogin.rcCard1.top + g_app.sc(110)};

		if (g_wlogin.creds.valid()) {
			g_wlogin.btnCopyUser = mkOwner(trW(StrId::LoginDlgBtnCopy).c_str(), IDC_LOGIN_BTN_COPY_USER,
						       c1R - btnW, g_wlogin.rcUserBox.top, btnW, btnH);
			g_wlogin.btnTogglePass =
				mkOwner(trW(StrId::LoginDlgBtnShow).c_str(), IDC_LOGIN_BTN_TOGGLE_PASS,
					c1R - btnW * 2 - gap, g_wlogin.rcPassBox.top, btnW, btnH);
			g_wlogin.btnCopyPass = mkOwner(trW(StrId::LoginDlgBtnCopy).c_str(), IDC_LOGIN_BTN_COPY_PASS,
						       c1R - btnW, g_wlogin.rcPassBox.top, btnW, btnH);
		}

		int c2L = g_wlogin.rcCard2.left + g_app.sc(14);
		int c2R = g_wlogin.rcCard2.right - g_app.sc(14);
		int c2W = c2R - c2L;
		int halfW = (c2W - g_app.sc(10)) / 2;

		g_wlogin.rcFrameNewUser = {c2L, g_wlogin.rcCard2.top + g_app.sc(52), c2R,
					   g_wlogin.rcCard2.top + g_app.sc(82)};
		g_wlogin.rcFrameNewPass = {c2L, g_wlogin.rcCard2.top + g_app.sc(106), c2L + halfW,
					   g_wlogin.rcCard2.top + g_app.sc(136)};
		g_wlogin.rcFrameConfirmPass = {c2L + halfW + g_app.sc(10), g_wlogin.rcCard2.top + g_app.sc(106), c2R,
					       g_wlogin.rcCard2.top + g_app.sc(136)};

		g_wlogin.editNewUser = mkEdit(utf8ToWide(g_wlogin.creds.username).c_str(),
					      trW(StrId::LoginDlgNewUser).c_str(), IDC_LOGIN_EDIT_NEW_USER, 0,
					      g_wlogin.rcFrameNewUser);
		g_wlogin.editNewPass = mkEdit(L"", trW(StrId::LoginDlgNewPass).c_str(), IDC_LOGIN_EDIT_NEW_PASS,
					      ES_PASSWORD, g_wlogin.rcFrameNewPass);
		g_wlogin.editConfirmPass =
			mkEdit(L"", trW(StrId::LoginDlgConfirmPass).c_str(), IDC_LOGIN_EDIT_CONFIRM_PASS, ES_PASSWORD,
			       g_wlogin.rcFrameConfirmPass);
		g_wlogin.btnUpdate = mkOwner(trW(StrId::LoginDlgBtnUpdate).c_str(), IDC_LOGIN_BTN_UPDATE,
					     c2R - g_app.sc(136), g_wlogin.rcCard2.top + g_app.sc(148), g_app.sc(136),
					     g_app.sc(30));

		BOOL canChange = g_wlogin.creds.valid() ? TRUE : FALSE;
		EnableWindow(g_wlogin.editNewUser, canChange);
		EnableWindow(g_wlogin.editNewPass, canChange);
		EnableWindow(g_wlogin.editConfirmPass, canChange);
		EnableWindow(g_wlogin.btnUpdate, canChange);

		g_wlogin.btnOpenWebUi = mkOwner(trW(StrId::BtnOpenWebUi).c_str(), IDC_LOGIN_BTN_OPEN_WEBUI, pad,
						rc.bottom - g_app.sc(44), g_app.sc(126), g_app.sc(30));
		g_wlogin.btnClose = mkOwner(trW(StrId::UpdBtnClose).c_str(), IDC_LOGIN_BTN_CLOSE,
					    pad + w - g_app.sc(96), rc.bottom - g_app.sc(44), g_app.sc(96),
					    g_app.sc(30));
		return 0;
	}

	case WM_DRAWITEM: {
		auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
		if (dis && dis->CtlType == ODT_BUTTON) {
			int id = static_cast<int>(dis->CtlID);
			COLORREF parentBg = (id == IDC_LOGIN_BTN_OPEN_WEBUI || id == IDC_LOGIN_BTN_CLOSE) ? kColBg
													  : kColCard;
			drawOwnerButton(dis, parentBg);
			return TRUE;
		}
		break;
	}

	case WM_CTLCOLOREDIT: {
		HDC hdc = reinterpret_cast<HDC>(wp);
		SetTextColor(hdc, g_wlogin.creds.valid() ? kColText : kColMuted);
		SetBkColor(hdc, kColInputBg);
		return reinterpret_cast<LRESULT>(g_app.brushInput);
	}

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT: {
		PAINTSTRUCT ps = {};
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT rc = {};
		GetClientRect(hwnd, &rc);

		HDC memDc = CreateCompatibleDC(hdc);
		HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
		HGDIOBJ oldBmp = SelectObject(memDc, bmp);

		FillRect(memDc, &rc, g_app.brushBg);
		SetBkMode(memDc, TRANSPARENT);

		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		HGDIOBJ oldFont = SelectObject(memDc, g_app.fontTitle);
		SetTextColor(memDc, kColText);
		RECT hdr = {pad, g_app.sc(14), pad + w, g_app.sc(40)};
		DrawTextW(memDc, trW(StrId::LoginDlgTitle).c_str(), -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT subRc = {pad, g_app.sc(42), pad + w, g_app.sc(62)};
		DrawTextW(memDc, trW(StrId::LoginDlgSubtitle).c_str(), -1, &subRc,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		// Card 1: Saved Credentials
		drawRoundedRect(memDc, g_wlogin.rcCard1, g_app.sc(10), kColCard, kColCardBorder, 1);
		int c1L = g_wlogin.rcCard1.left + g_app.sc(14);
		int c1R = g_wlogin.rcCard1.right - g_app.sc(14);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColText);
		RECT c1Hdr = {c1L, g_wlogin.rcCard1.top + g_app.sc(12), c1R, g_wlogin.rcCard1.top + g_app.sc(32)};
		DrawTextW(memDc, trW(StrId::LoginDlgCurrentSection).c_str(), -1, &c1Hdr,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		if (g_wlogin.creds.valid()) {
			SelectObject(memDc, g_app.fontBody);
			SetTextColor(memDc, kColMuted);
			RECT uLblRc = {c1L, g_wlogin.rcUserBox.top, g_wlogin.rcUserBox.left - g_app.sc(6),
				       g_wlogin.rcUserBox.bottom};
			std::wstring uLbl = trW(StrId::LblUsername) + L":";
			DrawTextW(memDc, uLbl.c_str(), -1, &uLblRc,
				  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

			drawRoundedRect(memDc, g_wlogin.rcUserBox, g_app.sc(6), kColInputBg, kColInputBorder, 1);
			SetTextColor(memDc, kColText);
			RECT uValRc = {g_wlogin.rcUserBox.left + g_app.sc(10), g_wlogin.rcUserBox.top,
				       g_wlogin.rcUserBox.right - g_app.sc(10), g_wlogin.rcUserBox.bottom};
			std::wstring uVal = utf8ToWide(g_wlogin.creds.username);
			DrawTextW(memDc, uVal.c_str(), -1, &uValRc,
				  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

			SetTextColor(memDc, kColMuted);
			RECT pLblRc = {c1L, g_wlogin.rcPassBox.top, g_wlogin.rcPassBox.left - g_app.sc(6),
				       g_wlogin.rcPassBox.bottom};
			std::wstring pLbl = trW(StrId::LblPassword) + L":";
			DrawTextW(memDc, pLbl.c_str(), -1, &pLblRc,
				  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

			drawRoundedRect(memDc, g_wlogin.rcPassBox, g_app.sc(6), kColInputBg, kColInputBorder, 1);
			SetTextColor(memDc, kColText);
			RECT pValRc = {g_wlogin.rcPassBox.left + g_app.sc(10), g_wlogin.rcPassBox.top,
				       g_wlogin.rcPassBox.right - g_app.sc(10), g_wlogin.rcPassBox.bottom};
			std::wstring pVal =
				g_wlogin.showPassword
					? utf8ToWide(g_wlogin.creds.password)
					: std::wstring(std::max<size_t>(8, g_wlogin.creds.password.size()), L'\x2022');
			DrawTextW(memDc, pVal.c_str(), -1, &pValRc,
				  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
		} else {
			SelectObject(memDc, g_app.fontBody);
			SetTextColor(memDc, kColMuted);
			RECT msgRc = {c1L, g_wlogin.rcCard1.top + g_app.sc(44), c1R,
				      g_wlogin.rcCard1.bottom - g_app.sc(12)};
			DrawTextW(memDc, trW(StrId::LoginDlgNotSignedIn).c_str(), -1, &msgRc, DT_LEFT | DT_WORDBREAK);
		}

		// Card 2: Change Sunshine Login (Optional)
		drawRoundedRect(memDc, g_wlogin.rcCard2, g_app.sc(10), kColCard, kColCardBorder, 1);
		int c2L = g_wlogin.rcCard2.left + g_app.sc(14);
		int c2R = g_wlogin.rcCard2.right - g_app.sc(14);

		SelectObject(memDc, g_app.fontSection);
		SetTextColor(memDc, kColText);
		RECT c2Hdr = {c2L, g_wlogin.rcCard2.top + g_app.sc(12), c2R, g_wlogin.rcCard2.top + g_app.sc(32)};
		DrawTextW(memDc, trW(StrId::LoginDlgChangeSection).c_str(), -1, &c2Hdr,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT nuLbl = {c2L, g_wlogin.rcCard2.top + g_app.sc(35), c2R, g_wlogin.rcCard2.top + g_app.sc(50)};
		DrawTextW(memDc, trW(StrId::LoginDlgNewUser).c_str(), -1, &nuLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		RECT npLbl = {g_wlogin.rcFrameNewPass.left, g_wlogin.rcCard2.top + g_app.sc(89),
			      g_wlogin.rcFrameNewPass.right, g_wlogin.rcCard2.top + g_app.sc(104)};
		DrawTextW(memDc, trW(StrId::LoginDlgNewPass).c_str(), -1, &npLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		RECT cpLbl = {g_wlogin.rcFrameConfirmPass.left, g_wlogin.rcCard2.top + g_app.sc(89),
			      g_wlogin.rcFrameConfirmPass.right, g_wlogin.rcCard2.top + g_app.sc(104)};
		DrawTextW(memDc, trW(StrId::LoginDlgConfirmPass).c_str(), -1, &cpLbl,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		auto drawEditFrame = [&](const RECT &fr, HWND ed) {
			bool foc = (g_wlogin.focusedEdit == ed);
			drawRoundedRect(memDc, fr, g_app.sc(6), kColInputBg, foc ? kColFocusBorder : kColInputBorder,
					1);
		};
		drawEditFrame(g_wlogin.rcFrameNewUser, g_wlogin.editNewUser);
		drawEditFrame(g_wlogin.rcFrameNewPass, g_wlogin.editNewPass);
		drawEditFrame(g_wlogin.rcFrameConfirmPass, g_wlogin.editConfirmPass);

		if (!g_wlogin.statusText.empty()) {
			SelectObject(memDc, g_app.fontSmall);
			SetTextColor(memDc, g_wlogin.statusIsError
						    ? kColRed
						    : (g_wlogin.statusIsSuccess ? kColGreen : kColMuted));
			DrawTextW(memDc, g_wlogin.statusText.c_str(), -1, &g_wlogin.rcStatus,
				  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
		}

		SelectObject(memDc, oldFont);
		BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
		SelectObject(memDc, oldBmp);
		DeleteObject(bmp);
		DeleteDC(memDc);
		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_COMMAND: {
		int id = LOWORD(wp);
		int code = HIWORD(wp);
		HWND ctrl = reinterpret_cast<HWND>(lp);
		if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
			g_wlogin.focusedEdit = (code == EN_SETFOCUS) ? ctrl : nullptr;
			InvalidateRect(hwnd, &g_wlogin.rcCard2, FALSE);
			return 0;
		}
		if (id == IDCANCEL) {
			closeWebLoginDialog(hwnd);
			return 0;
		}
		if (code == BN_CLICKED) {
			if (id == IDC_LOGIN_BTN_COPY_USER && g_wlogin.creds.valid()) {
				copyTextToClipboard(hwnd, g_wlogin.creds.username);
				setWebLoginStatus(tr(StrId::LoginDlgCopiedUser), false, true);
			} else if (id == IDC_LOGIN_BTN_COPY_PASS && g_wlogin.creds.valid()) {
				copyTextToClipboard(hwnd, g_wlogin.creds.password);
				setWebLoginStatus(tr(StrId::LoginDlgCopiedPass), false, true);
			} else if (id == IDC_LOGIN_BTN_TOGGLE_PASS && g_wlogin.creds.valid()) {
				g_wlogin.showPassword = !g_wlogin.showPassword;
				SetWindowTextW(g_wlogin.btnTogglePass,
					       trW(g_wlogin.showPassword ? StrId::LoginDlgBtnHide
									 : StrId::LoginDlgBtnShow)
						       .c_str());
				InvalidateRect(g_wlogin.btnTogglePass, nullptr, FALSE);
				InvalidateRect(hwnd, &g_wlogin.rcPassBox, FALSE);
			} else if (id == IDC_LOGIN_BTN_UPDATE && !g_wlogin.busy && g_wlogin.creds.valid()) {
				std::string nu = getEditTextUtf8(g_wlogin.editNewUser);
				while (!nu.empty() && std::isspace(static_cast<unsigned char>(nu.front())))
					nu.erase(nu.begin());
				while (!nu.empty() && std::isspace(static_cast<unsigned char>(nu.back())))
					nu.pop_back();
				std::string np = getEditTextUtf8(g_wlogin.editNewPass);
				std::string cp = getEditTextUtf8(g_wlogin.editConfirmPass);
				if (nu.empty() || np.empty()) {
					setWebLoginStatus(tr(StrId::LoginDlgErrFillAll), true, false);
					return 0;
				}
				if (np != cp) {
					setWebLoginStatus(tr(StrId::LoginDlgErrMismatch), true, false);
					return 0;
				}
				g_wlogin.busy = true;
				EnableWindow(g_wlogin.btnUpdate, FALSE);
				setWebLoginStatus(tr(StrId::LoginDlgUpdating), false, false);

				auto dlgBridge = g_wlogin.bridge;
				auto appBridge = g_app.bridge;
				SunshineCredentials curCopy = g_wlogin.creds;
				SunshineCredentials nextCreds{nu, np};
				std::thread([dlgBridge, appBridge, curCopy, nextCreds]() {
					std::string err;
					bool ok = SunshineApi::changeCredentials(curCopy, nextCreds, err);
					if (ok) {
						std::lock_guard<std::mutex> lock(appBridge->mutex);
						appBridge->creds = nextCreds;
					}
					auto *res = new WebLoginChangeResult{ok, nextCreds, err};
					if (!dlgBridge->post(WM_APP_WEB_LOGIN_DONE, 0, reinterpret_cast<LPARAM>(res))) {
						delete res;
					}
				}).detach();
			} else if (id == IDC_LOGIN_BTN_OPEN_WEBUI) {
				ShellExecuteW(hwnd, L"open", L"https://localhost:47990", nullptr, nullptr,
					      SW_SHOWNORMAL);
			} else if (id == IDC_LOGIN_BTN_CLOSE) {
				closeWebLoginDialog(hwnd);
			}
		}
		return 0;
	}

	case WM_APP_WEB_LOGIN_DONE: {
		auto *res = reinterpret_cast<WebLoginChangeResult *>(lp);
		g_wlogin.busy = false;
		EnableWindow(g_wlogin.btnUpdate, g_wlogin.creds.valid() ? TRUE : FALSE);
		if (res) {
			if (res->ok) {
				g_wlogin.creds = res->newCreds;
				g_wlogin.showPassword = false;
				if (g_wlogin.btnTogglePass) {
					SetWindowTextW(g_wlogin.btnTogglePass, trW(StrId::LoginDlgBtnShow).c_str());
					InvalidateRect(g_wlogin.btnTogglePass, nullptr, FALSE);
				}
				SetWindowTextW(g_wlogin.editNewPass, L"");
				SetWindowTextW(g_wlogin.editConfirmPass, L"");
				InvalidateRect(hwnd, &g_wlogin.rcCard1, FALSE);
				setWebLoginStatus(tr(StrId::LoginDlgUpdated), false, true);
			} else {
				setWebLoginStatus(res->error, true, false);
			}
			delete res;
		}
		return 0;
	}

	case WM_CLOSE:
		closeWebLoginDialog(hwnd);
		return 0;

	case WM_DESTROY:
		g_wlogin.done = true;
		g_wlogin.hwnd = nullptr;
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void showWebUiLoginDialog()
{
	static bool regDone = false;
	if (!regDone) {
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = WebLoginDlgProc;
		wc.hInstance = g_app.hInst;
		wc.hIcon = LoadIconW(g_app.hInst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = L"MoonlightOBSWebLoginDlg";
		RegisterClassExW(&wc);
		regDone = true;
	}

	g_wlogin = WebLoginDialogState{};
	g_wlogin.bridge = std::make_shared<WorkerBridge>();
	{
		std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
		g_wlogin.creds = g_app.bridge->creds;
	}

	int w = g_app.sc(560);
	int h = g_app.sc(478);
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	RECT adj = {0, 0, w, h};
	AdjustWindowRectExForDpi(&adj, style, FALSE, WS_EX_DLGMODALFRAME, static_cast<UINT>(g_app.dpi));
	int totalW = adj.right - adj.left;
	int totalH = adj.bottom - adj.top;

	RECT parentRc = {};
	GetWindowRect(g_app.hwnd, &parentRc);
	int px = parentRc.left + ((parentRc.right - parentRc.left) - totalW) / 2;
	int py = parentRc.top + ((parentRc.bottom - parentRc.top) - totalH) / 2;

	ModalScope modalGuard;
	EnableWindow(g_app.hwnd, FALSE);
	HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MoonlightOBSWebLoginDlg", trW(StrId::LoginDlgTitle).c_str(),
				   style, px, py, totalW, totalH, g_app.hwnd, nullptr, g_app.hInst, nullptr);
	if (!dlg) {
		EnableWindow(g_app.hwnd, TRUE);
		return;
	}
	ShowWindow(dlg, SW_SHOW);
	UpdateWindow(dlg);
	SetFocus(g_wlogin.btnClose);

	MSG msg = {};
	BOOL gm = 0;
	while (!g_wlogin.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
		if (!IsDialogMessageW(dlg, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	if (gm == 0) {
		PostQuitMessage(static_cast<int>(msg.wParam));
	}

	EnableWindow(g_app.hwnd, TRUE);
	SetForegroundWindow(g_app.hwnd);
	triggerImmediatePoll();
}

// --- In-App Signed Update Modal Dialog ---

struct UpdateDownloadDonePayload {
	bool ok = false;
	std::string savedPath;
	std::string error;
	void *lockHandle = nullptr;
};

struct SenderUpdateDialogState {
	HWND hwnd = nullptr;
	HWND editNotes = nullptr;
	HWND btnGithub = nullptr;
	HWND btnDismiss = nullptr;
	HWND btnInstall = nullptr;
	moonlight_obs::ReleaseInfo release;
	bool fromStartup = false;
	bool canRunInstaller = false;
	bool downloading = false;
	bool closeAfterCancel = false;
	bool launchedInstaller = false;
	bool done = false;
	int progressPct = -1; // -1 = indeterminate, 0..100 = determinate
	int pulsePhase = 0;
	std::wstring statusText;
	bool statusIsError = false;
	RECT rcNotesFrame = {};
	RECT rcProgress = {};
	RECT rcStatus = {};
	std::atomic<bool> cancelFlag{false};
	std::thread downloadThread;
	void *lockedInstallerHandle = nullptr;
	std::shared_ptr<WorkerBridge> bridge;
};

SenderUpdateDialogState g_upd;

void releaseUpdLockedHandle()
{
	if (g_upd.lockedInstallerHandle && g_upd.lockedInstallerHandle != INVALID_HANDLE_VALUE) {
		CloseHandle(static_cast<HANDLE>(g_upd.lockedInstallerHandle));
		g_upd.lockedInstallerHandle = nullptr;
	}
}

void openTrustedSenderReleasePage(HWND parent, const std::string &url)
{
	const std::string target = moonlight_obs::UpdateChecker::isTrustedReleasePageUrl(url)
					   ? url
					   : std::string(moonlight_obs::UpdateChecker::kReleasesPageUrl);
	ShellExecuteW(parent, L"open", utf8ToWide(target).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring formatPlainReleaseNotes(const std::string &rawNotes)
{
	std::string s = rawNotes;
	// Strip markdown image tags ![alt](url) so notes stay crisp plain text
	size_t pos = 0;
	while ((pos = s.find("![", pos)) != std::string::npos) {
		size_t mid = s.find("](", pos + 2);
		size_t end = (mid != std::string::npos) ? s.find(')', mid + 2) : std::string::npos;
		if (end != std::string::npos) {
			s.erase(pos, end - pos + 1);
		} else {
			break;
		}
	}
	// Trim leading/trailing whitespace
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
		s.erase(s.begin());
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
		s.pop_back();
	if (s.empty()) {
		return trW(StrId::UpdNoNotes);
	}
	// Normalize line endings to CRLF for Win32 multiline EDIT
	std::string crlf;
	crlf.reserve(s.size() + 64);
	for (size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '\r') {
			continue;
		}
		if (s[i] == '\n') {
			crlf += "\r\n";
		} else {
			crlf.push_back(s[i]);
		}
	}
	return utf8ToWide(crlf);
}

void closeUpdDialog(HWND hwnd)
{
	if (g_upd.bridge) {
		std::lock_guard<std::mutex> lock(g_upd.bridge->mutex);
		g_upd.bridge->alive = false;
		g_upd.bridge->hwnd = nullptr;
	}
	KillTimer(hwnd, IDT_UPD_PULSE);
	if (g_app.hwnd) {
		EnableWindow(g_app.hwnd, TRUE);
	}
	DestroyWindow(hwnd);
}

void startUpdDownload(HWND hwnd)
{
	if (!g_upd.canRunInstaller ||
	    !moonlight_obs::UpdateChecker::isTrustedInstallerUrl(g_upd.release.installerUrl)) {
		openTrustedSenderReleasePage(hwnd, g_upd.release.htmlUrl);
		closeUpdDialog(hwnd);
		return;
	}
	if (g_upd.downloading)
		return;
	if (g_upd.downloadThread.joinable()) {
		g_upd.downloadThread.join();
	}

	g_upd.downloading = true;
	g_upd.closeAfterCancel = false;
	g_upd.cancelFlag.store(false);
	g_upd.progressPct = -1;
	g_upd.pulsePhase = 0;
	g_upd.statusIsError = false;
	g_upd.statusText = trFmtW(StrId::UpdDownloading, g_upd.release.version);

	EnableWindow(g_upd.btnInstall, FALSE);
	SetWindowTextW(g_upd.btnDismiss, trW(StrId::BtnCancel).c_str());
	EnableWindow(g_upd.btnDismiss, TRUE);
	SetTimer(hwnd, IDT_UPD_PULSE, 50, nullptr);
	InvalidateRect(hwnd, nullptr, FALSE);

	std::string url = g_upd.release.installerUrl;
	std::string ua = std::string("moonlight-obs-sender/") + MOONLIGHT_SENDER_VERSION + " (Paragon Tweaks)";
	auto bridge = g_upd.bridge;

	g_upd.downloadThread = std::thread([bridge, url, ua]() {
		std::string destUtf8;
		void *hLock = nullptr;
		std::string err;
		int lastPostedPct = -2;
		bool ok = moonlight_obs::UpdateChecker::downloadInstallerLocked(
			url, ua,
			[bridge, &lastPostedPct](uint64_t done, uint64_t total) {
				int pct = (total > 0) ? static_cast<int>((done * 100) / total) : -1;
				if (pct != lastPostedPct) {
					lastPostedPct = pct;
					bridge->post(WM_APP_UPD_DL_PROGRESS, static_cast<WPARAM>(pct), 0);
				}
			},
			&g_upd.cancelFlag, destUtf8, &hLock, err);

		// Re-check cancel flag before verification so cancelling never proceeds into WinVerifyTrust / launch
		if (ok && g_upd.cancelFlag.load()) {
			moonlight_obs::UpdateChecker::cleanupTempInstaller(destUtf8, hLock);
			ok = false;
			err = "Download cancelled";
		}

		// Authenticode gate using the exact exclusively locked read-only handle (WINTRUST_FILE_INFO.hFile)
		if (ok) {
			bridge->post(WM_APP_UPD_DL_VERIFYING, 0, 0);
			std::string sigErr;
			if (!moonlight_obs::UpdateChecker::verifyInstallerSignatureHandle(destUtf8, hLock, sigErr)) {
				moonlight_obs::UpdateChecker::cleanupTempInstaller(destUtf8, hLock);
				ok = false;
				err = sigErr + ". The downloaded file was deleted. Please download the installer manually from " +
				      std::string(moonlight_obs::UpdateChecker::kReleasesPageUrl);
			}
		}

		// Re-check cancel flag after verification so cancelling during WinVerifyTrust never launches setup
		if (ok && g_upd.cancelFlag.load()) {
			moonlight_obs::UpdateChecker::cleanupTempInstaller(destUtf8, hLock);
			ok = false;
			err = "Download cancelled";
		}

		auto *payload = new UpdateDownloadDonePayload{ok, destUtf8, err, hLock};
		if (!bridge->post(WM_APP_UPD_DL_DONE, 0, reinterpret_cast<LPARAM>(payload))) {
			moonlight_obs::UpdateChecker::cleanupTempInstaller(payload->savedPath, payload->lockHandle);
			delete payload;
		}
	});
}

LRESULT CALLBACK UpdDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE: {
		g_upd.hwnd = hwnd;
		{
			std::lock_guard<std::mutex> lock(g_upd.bridge->mutex);
			g_upd.bridge->hwnd = hwnd;
			g_upd.bridge->alive = true;
		}
		BOOL dark = TRUE;
		DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

		RECT rc = {};
		GetClientRect(hwnd, &rc);
		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		g_upd.rcNotesFrame = {pad, g_app.sc(76), pad + w, rc.bottom - g_app.sc(104)};
		g_upd.rcProgress = {pad, rc.bottom - g_app.sc(92), pad + w, rc.bottom - g_app.sc(82)};
		g_upd.rcStatus = {pad, rc.bottom - g_app.sc(78), pad + w, rc.bottom - g_app.sc(52)};

		std::wstring notesTxt = formatPlainReleaseNotes(g_upd.release.releaseNotes);
		g_upd.editNotes = CreateWindowExW(
			0, L"EDIT", notesTxt.c_str(),
			WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
			g_upd.rcNotesFrame.left + g_app.sc(8), g_upd.rcNotesFrame.top + g_app.sc(6),
			(g_upd.rcNotesFrame.right - g_upd.rcNotesFrame.left) - g_app.sc(16),
			(g_upd.rcNotesFrame.bottom - g_upd.rcNotesFrame.top) - g_app.sc(12), hwnd,
			reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_UPD_EDIT_NOTES)), nullptr, nullptr);
		SendMessageW(g_upd.editNotes, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontSmall), TRUE);
		SetWindowTheme(g_upd.editNotes, L"DarkMode_Explorer", nullptr);

		auto mkOwner = [&](const wchar_t *txt, int id, DWORD extra, int x, int y, int bw, int bh) {
			HWND b = CreateWindowExW(0, L"BUTTON", txt,
						 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW | extra, x, y, bw,
						 bh, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
						 nullptr);
			SetWindowLongPtrW(b, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkBtnSubclassProc));
			return b;
		};

		int btnY = rc.bottom - g_app.sc(44);
		int btnH = g_app.sc(30);
		int ghW = g_app.sc(132);
		int instW = g_app.sc(196);
		int disW = g_app.sc(168);
		g_upd.btnGithub = mkOwner(trW(StrId::UpdBtnGitHub).c_str(), IDC_UPD_BTN_GITHUB, WS_GROUP, pad, btnY,
					  ghW, btnH);
		g_upd.btnInstall = mkOwner(
			trW(g_upd.canRunInstaller ? StrId::UpdBtnDownloadInstall : StrId::UpdBtnDownloadRelease).c_str(),
			IDC_UPD_BTN_INSTALL, 0, pad + w - instW, btnY, instW, btnH);
		g_upd.btnDismiss = mkOwner(trW(g_upd.fromStartup ? StrId::UpdBtnSkip : StrId::UpdBtnClose).c_str(),
					   IDC_UPD_BTN_DISMISS, 0, pad + w - instW - g_app.sc(8) - disW, btnY, disW,
					   btnH);
		return 0;
	}

	case WM_TIMER:
		if (wp == IDT_UPD_PULSE && g_upd.downloading && g_upd.progressPct < 0) {
			g_upd.pulsePhase = (g_upd.pulsePhase + 4) % 100;
			InvalidateRect(hwnd, &g_upd.rcProgress, FALSE);
			return 0;
		}
		break;

	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLOREDIT: {
		HDC hdc = reinterpret_cast<HDC>(wp);
		SetTextColor(hdc, kColText);
		SetBkColor(hdc, kColInputBg);
		return reinterpret_cast<LRESULT>(g_app.brushInput);
	}

	case WM_DRAWITEM: {
		auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
		if (dis && dis->CtlType == ODT_BUTTON) {
			drawOwnerButton(dis, kColBg);
			return TRUE;
		}
		break;
	}

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT: {
		PAINTSTRUCT ps = {};
		HDC hdc = BeginPaint(hwnd, &ps);
		RECT rc = {};
		GetClientRect(hwnd, &rc);

		HDC memDc = CreateCompatibleDC(hdc);
		HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
		HGDIOBJ oldBmp = SelectObject(memDc, bmp);

		FillRect(memDc, &rc, g_app.brushBg);
		SetBkMode(memDc, TRANSPARENT);

		int pad = g_app.sc(20);
		int w = rc.right - pad * 2;

		HGDIOBJ oldFont = SelectObject(memDc, g_app.fontTitle);
		SetTextColor(memDc, kColText);
		std::wstring headTxt = trFmtW(StrId::UpdHeading, g_upd.release.version);
		RECT hdr = {pad, g_app.sc(14), pad + w, g_app.sc(42)};
		DrawTextW(memDc, headTxt.c_str(), -1, &hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		std::wstring subTxt = trFmtW(StrId::UpdSubheading, MOONLIGHT_SENDER_VERSION, g_upd.release.version);
		RECT subRc = {pad, g_app.sc(44), pad + w, g_app.sc(64)};
		DrawTextW(memDc, subTxt.c_str(), -1, &subRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		drawRoundedRect(memDc, g_upd.rcNotesFrame, g_app.sc(8), kColInputBg, kColInputBorder, 1);

		if (g_upd.downloading || g_upd.progressPct == 100) {
			drawRoundedRect(memDc, g_upd.rcProgress, g_app.sc(4), kColInputBg, kColCardBorder, 1);
			int trackW = g_upd.rcProgress.right - g_upd.rcProgress.left - 2;
			if (trackW > 4) {
				if (g_upd.progressPct >= 0) {
					int fillW = (trackW * std::clamp(g_upd.progressPct, 0, 100)) / 100;
					if (fillW > 2) {
						RECT fr = {g_upd.rcProgress.left + 1, g_upd.rcProgress.top + 1,
							   g_upd.rcProgress.left + 1 + fillW, g_upd.rcProgress.bottom - 1};
						drawRoundedRect(memDc, fr, g_app.sc(3), kColGreen, kColGreen, 0);
					}
				} else {
					int segW = std::max(g_app.sc(44), trackW / 4);
					int travel = trackW - segW;
					int offset = (travel > 0) ? ((g_upd.pulsePhase * travel) / 100) : 0;
					RECT fr = {g_upd.rcProgress.left + 1 + offset, g_upd.rcProgress.top + 1,
						   g_upd.rcProgress.left + 1 + offset + segW, g_upd.rcProgress.bottom - 1};
					drawRoundedRect(memDc, fr, g_app.sc(3), kColFocusBorder, kColFocusBorder, 0);
				}
			}
		}

		if (!g_upd.statusText.empty()) {
			SelectObject(memDc, g_app.fontSmall);
			SetTextColor(memDc, g_upd.statusIsError ? kColRed
								: (g_upd.progressPct == 100 ? kColGreen : kColMuted));
			DrawTextW(memDc, g_upd.statusText.c_str(), -1, &g_upd.rcStatus,
				  DT_LEFT | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
		}

		SelectObject(memDc, oldFont);
		BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDc, 0, 0, SRCCOPY);
		SelectObject(memDc, oldBmp);
		DeleteObject(bmp);
		DeleteDC(memDc);

		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_APP_UPD_DL_PROGRESS: {
		if (g_upd.downloading && !g_upd.cancelFlag.load()) {
			int pct = static_cast<int>(wp);
			g_upd.progressPct = pct;
			if (pct >= 0) {
				KillTimer(hwnd, IDT_UPD_PULSE);
				g_upd.statusText =
					trFmtW(StrId::UpdDownloadingPct, g_upd.release.version, std::to_string(pct));
			} else {
				g_upd.statusText = trFmtW(StrId::UpdDownloading, g_upd.release.version);
			}
			InvalidateRect(hwnd, &g_upd.rcProgress, FALSE);
			InvalidateRect(hwnd, &g_upd.rcStatus, FALSE);
		}
		return 0;
	}

	case WM_APP_UPD_DL_VERIFYING: {
		if (g_upd.downloading && !g_upd.cancelFlag.load()) {
			g_upd.progressPct = 100;
			KillTimer(hwnd, IDT_UPD_PULSE);
			g_upd.statusText = trW(StrId::UpdVerifying);
			InvalidateRect(hwnd, &g_upd.rcProgress, FALSE);
			InvalidateRect(hwnd, &g_upd.rcStatus, FALSE);
		}
		return 0;
	}

	case WM_APP_UPD_DL_DONE: {
		auto *res = reinterpret_cast<UpdateDownloadDonePayload *>(lp);
		g_upd.downloading = false;
		KillTimer(hwnd, IDT_UPD_PULSE);
		if (g_upd.downloadThread.joinable()) {
			g_upd.downloadThread.join();
		}
		releaseUpdLockedHandle();

		if (!res)
			return 0;
		g_upd.lockedInstallerHandle = res->lockHandle;
		bool ok = res->ok;
		std::string savedPath = res->savedPath;
		std::string err = res->error;
		delete res;

		// H1 guard: never launch an installer if the user clicked Cancel / X / Esc during verification
		if (!moonlight_obs::UpdateChecker::shouldLaunchVerifiedInstaller(ok, g_upd.cancelFlag.load())) {
			moonlight_obs::UpdateChecker::cleanupTempInstaller(savedPath, g_upd.lockedInstallerHandle);
			ok = false;
		}

		if (!ok) {
			releaseUpdLockedHandle();
			g_upd.progressPct = -1;
			EnableWindow(g_upd.btnInstall, TRUE);
			EnableWindow(g_upd.btnDismiss, TRUE);
			SetWindowTextW(g_upd.btnDismiss,
				       trW(g_upd.fromStartup ? StrId::UpdBtnSkip : StrId::UpdBtnClose).c_str());
			if (g_upd.cancelFlag.load()) {
				if (g_upd.closeAfterCancel) {
					closeUpdDialog(hwnd);
					return 0;
				}
				g_upd.statusIsError = false;
				g_upd.statusText = trW(StrId::UpdCancelled);
			} else {
				g_upd.statusIsError = true;
				g_upd.statusText = utf8ToWide(err);
			}
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}

		g_upd.progressPct = 100;
		g_upd.statusIsError = false;
		g_upd.statusText = trW(StrId::UpdLaunching);
		InvalidateRect(hwnd, nullptr, FALSE);
		UpdateWindow(hwnd);

		std::string canonicalPath =
			moonlight_obs::UpdateChecker::resolveLockedLaunchPath(g_upd.lockedInstallerHandle);
		std::wstring wPath = utf8ToWide(canonicalPath.empty() ? savedPath : canonicalPath);
		HINSTANCE hExec = ShellExecuteW(nullptr, L"open", wPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		if (reinterpret_cast<intptr_t>(hExec) <= 32) {
			moonlight_obs::UpdateChecker::cleanupTempInstaller(savedPath, g_upd.lockedInstallerHandle);
			g_upd.progressPct = -1;
			g_upd.statusIsError = true;
			g_upd.statusText = trW(StrId::UpdLaunchFailed);
			EnableWindow(g_upd.btnInstall, TRUE);
			EnableWindow(g_upd.btnDismiss, TRUE);
			SetWindowTextW(g_upd.btnDismiss,
				       trW(g_upd.fromStartup ? StrId::UpdBtnSkip : StrId::UpdBtnClose).c_str());
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		releaseUpdLockedHandle();

		g_upd.launchedInstaller = true;
		closeUpdDialog(hwnd);
		return 0;
	}

	case WM_COMMAND: {
		int id = LOWORD(wp);
		if (id == IDOK) {
			HWND focused = GetFocus();
			if (focused == g_upd.btnGithub) {
				SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_UPD_BTN_GITHUB, BN_CLICKED), 0);
			} else if (focused == g_upd.btnDismiss) {
				SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_UPD_BTN_DISMISS, BN_CLICKED), 0);
			} else if (focused == g_upd.btnInstall) {
				SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_UPD_BTN_INSTALL, BN_CLICKED), 0);
			}
			return 0;
		}
		if (id == IDCANCEL) {
			SendMessageW(hwnd, WM_CLOSE, 0, 0);
			return 0;
		}
		if (HIWORD(wp) == BN_CLICKED) {
			if (id == IDC_UPD_BTN_GITHUB) {
				openTrustedSenderReleasePage(hwnd, g_upd.release.htmlUrl);
			} else if (id == IDC_UPD_BTN_INSTALL) {
				startUpdDownload(hwnd);
			} else if (id == IDC_UPD_BTN_DISMISS) {
				if (g_upd.downloading) {
					g_upd.closeAfterCancel = false;
					g_upd.cancelFlag.store(true);
					g_upd.statusIsError = false;
					g_upd.statusText = trW(StrId::UpdCancelling);
					EnableWindow(g_upd.btnDismiss, FALSE);
					InvalidateRect(hwnd, &g_upd.rcStatus, FALSE);
				} else {
					if (g_upd.fromStartup) {
						g_app.settings.dismissedUpdateVersion = g_upd.release.version;
						SunshineApi::saveSettings(g_app.settings);
					}
					closeUpdDialog(hwnd);
				}
			}
		}
		return 0;
	}

	case WM_CLOSE:
		// Closing via X / Esc never permanently skips the version, and never blocks UI during download cancel.
		if (g_upd.downloading) {
			g_upd.closeAfterCancel = true;
			g_upd.cancelFlag.store(true);
			g_upd.statusIsError = false;
			g_upd.statusText = trW(StrId::UpdCancelling);
			EnableWindow(g_upd.btnDismiss, FALSE);
			InvalidateRect(hwnd, &g_upd.rcStatus, FALSE);
			return 0;
		}
		closeUpdDialog(hwnd);
		return 0;

	case WM_DESTROY:
		// Mark bridge dead BEFORE cancelling/joining so late worker completions clean up their handle immediately
		if (g_upd.bridge) {
			std::lock_guard<std::mutex> lock(g_upd.bridge->mutex);
			g_upd.bridge->alive = false;
			g_upd.bridge->hwnd = nullptr;
		}
		g_upd.cancelFlag.store(true);
		if (g_upd.downloadThread.joinable()) {
			g_upd.downloadThread.join();
		}
		releaseUpdLockedHandle();
		g_upd.done = true;
		g_upd.hwnd = nullptr;
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void showSenderUpdateDialog(const moonlight_obs::ReleaseInfo &release, bool fromStartup)
{
	// Re-entrancy guard: never overwrite live dialog state if an update dialog is already open
	if (g_upd.hwnd && IsWindow(g_upd.hwnd)) {
		SetForegroundWindow(g_upd.hwnd);
		return;
	}

	static bool regDone = false;
	if (!regDone) {
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(wc);
		wc.lpfnWndProc = UpdDlgProc;
		wc.hInstance = g_app.hInst;
		wc.hIcon = LoadIconW(g_app.hInst, MAKEINTRESOURCEW(1));
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = L"MoonlightOBSUpdDlg";
		RegisterClassExW(&wc);
		regDone = true;
	}

	if (g_upd.downloadThread.joinable()) {
		g_upd.cancelFlag.store(true);
		g_upd.downloadThread.join();
	}
	releaseUpdLockedHandle();

	g_upd.hwnd = nullptr;
	g_upd.editNotes = nullptr;
	g_upd.btnGithub = nullptr;
	g_upd.btnDismiss = nullptr;
	g_upd.btnInstall = nullptr;
	g_upd.release = release;
	g_upd.fromStartup = fromStartup;
	g_upd.canRunInstaller =
		!release.installerUrl.empty() && moonlight_obs::UpdateChecker::isTrustedInstallerUrl(release.installerUrl);
	g_upd.downloading = false;
	g_upd.closeAfterCancel = false;
	g_upd.launchedInstaller = false;
	g_upd.done = false;
	g_upd.progressPct = -1;
	g_upd.pulsePhase = 0;
	g_upd.statusIsError = false;
	g_upd.statusText = fromStartup ? trW(StrId::UpdDismissHint) : L"";
	g_upd.cancelFlag.store(false);
	g_upd.bridge = std::make_shared<WorkerBridge>();

	int w = g_app.sc(604);
	int h = g_app.sc(420);
	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
	RECT adj = {0, 0, w, h};
	AdjustWindowRectExForDpi(&adj, style, FALSE, WS_EX_DLGMODALFRAME, static_cast<UINT>(g_app.dpi));
	int totalW = adj.right - adj.left;
	int totalH = adj.bottom - adj.top;

	RECT parentRc = {};
	GetWindowRect(g_app.hwnd, &parentRc);
	int px = parentRc.left + ((parentRc.right - parentRc.left) - totalW) / 2;
	int py = parentRc.top + ((parentRc.bottom - parentRc.top) - totalH) / 2;

	ModalScope modalGuard;
	EnableWindow(g_app.hwnd, FALSE);
	HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MoonlightOBSUpdDlg", trW(StrId::MsgUpdateAvailTitle).c_str(),
				   style, px, py, totalW, totalH, g_app.hwnd, nullptr, g_app.hInst, nullptr);
	if (!dlg) {
		EnableWindow(g_app.hwnd, TRUE);
		return;
	}
	ShowWindow(dlg, SW_SHOW);
	UpdateWindow(dlg);
	// Neutral initial focus on release notes so accidental Space/Enter neither downloads nor permanently skips
	SetFocus(g_upd.editNotes);

	MSG msg = {};
	BOOL gm = 0;
	while (!g_upd.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
		if (!IsDialogMessageW(dlg, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	if (gm == 0) {
		PostQuitMessage(static_cast<int>(msg.wParam));
	}

	EnableWindow(g_app.hwnd, TRUE);
	SetForegroundWindow(g_app.hwnd);

	if (g_upd.launchedInstaller && g_app.hwnd) {
		// Close Sender cleanly so Inno Setup can update MoonlightOBS-Sender.exe without file-in-use prompts
		PostMessageW(g_app.hwnd, WM_CLOSE, 0, 0);
	}
}

void recreateFonts()
{
	auto del = [](HFONT &f) {
		if (f) {
			DeleteObject(f);
			f = nullptr;
		}
	};
	del(g_app.fontTitle);
	del(g_app.fontSection);
	del(g_app.fontBody);
	del(g_app.fontSmall);
	del(g_app.fontPin);

	auto mkFont = [&](int pt, int weight) {
		return CreateFontW(-MulDiv(pt, g_app.dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
				   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
				   L"Segoe UI");
	};
	g_app.fontTitle = mkFont(15, FW_SEMIBOLD);
	g_app.fontSection = mkFont(10, FW_SEMIBOLD);
	g_app.fontBody = mkFont(9, FW_NORMAL);
	g_app.fontSmall = mkFont(8, FW_NORMAL);
	g_app.fontPin = mkFont(16, FW_BOLD);

	if (g_app.editPin)
		SendMessageW(g_app.editPin, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontPin), TRUE);
	if (g_app.editDevName)
		SendMessageW(g_app.editDevName, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
	if (g_app.editUser)
		SendMessageW(g_app.editUser, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
	if (g_app.editPass)
		SendMessageW(g_app.editPass, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
	if (g_app.listClients) {
		SendMessageW(g_app.listClients, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
		SendMessageW(g_app.listClients, LB_SETITEMHEIGHT, 0, g_app.sc(24));
	}
}

void layoutControls()
{
	RECT rc = {};
	GetClientRect(g_app.hwnd, &rc);
	int pad = g_app.sc(18);
	int w = rc.right - pad * 2;

	auto mv = [](HWND h, int x, int y, int bw, int bh) {
		if (h)
			SetWindowPos(h, nullptr, x, y, bw, bh, SWP_NOZORDER | SWP_NOACTIVATE);
	};

	// Card 1: y = 66 .. 212 (146px tall, equal 16px top/bottom margins)
	int c1Top = g_app.sc(66);
	int col2W = g_app.sc(152);
	int col1W = g_app.sc(124);
	int col2X = pad + w - g_app.sc(16) - col2W;
	int col1X = col2X - g_app.sc(8) - col1W;
	mv(g_app.btnCopyIp, col1X, c1Top + g_app.sc(16), col1W, g_app.sc(30));
	mv(g_app.btnRestartSvc, col2X, c1Top + g_app.sc(16), col2W, g_app.sc(30));

	mv(g_app.chkAutoOpt, pad + g_app.sc(16), c1Top + g_app.sc(103), col1X - (pad + g_app.sc(24)), g_app.sc(30));
	mv(g_app.btnOptimize, col1X, c1Top + g_app.sc(103), col1W, g_app.sc(30));
	mv(g_app.btnAdvanced, col2X, c1Top + g_app.sc(103), col2W, g_app.sc(30));

	// Card 2: y = 224 .. 410 (186px tall)
	int pTop = g_app.sc(224);
	g_app.rcFramePin = {pad + g_app.sc(16), pTop + g_app.sc(90), pad + g_app.sc(140), pTop + g_app.sc(126)};
	g_app.rcFrameDevName = {pad + g_app.sc(152), pTop + g_app.sc(90), pad + w - g_app.sc(16), pTop + g_app.sc(126)};
	positionEditInFrame(g_app.editPin, g_app.rcFramePin, g_app.fontPin);
	positionEditInFrame(g_app.editDevName, g_app.rcFrameDevName, g_app.fontBody);

	mv(g_app.btnPair, pad + g_app.sc(16), pTop + g_app.sc(138), g_app.sc(142), g_app.sc(30));
	mv(g_app.btnCancelPair, pad + g_app.sc(166), pTop + g_app.sc(138), g_app.sc(104), g_app.sc(30));

	// Card 2 existing Sunshine login controls (aligned frames)
	g_app.rcFrameUser = {pad + g_app.sc(16), pTop + g_app.sc(94), pad + g_app.sc(234), pTop + g_app.sc(124)};
	g_app.rcFramePass = {pad + g_app.sc(246), pTop + g_app.sc(94), pad + w - g_app.sc(16), pTop + g_app.sc(124)};
	positionEditInFrame(g_app.editUser, g_app.rcFrameUser, g_app.fontBody);
	positionEditInFrame(g_app.editPass, g_app.rcFramePass, g_app.fontBody);
	mv(g_app.btnLogin, pad + g_app.sc(16), pTop + g_app.sc(138), g_app.sc(120), g_app.sc(30));
	mv(g_app.btnResetLogin, pad + g_app.sc(144), pTop + g_app.sc(138), g_app.sc(228), g_app.sc(30));

	// Card 3: y = 422 .. 562 (140px tall)
	int lTop = g_app.sc(422);
	g_app.rcFrameList = {pad + g_app.sc(16), lTop + g_app.sc(38), col2X - g_app.sc(10), lTop + g_app.sc(124)};
	mv(g_app.listClients, g_app.rcFrameList.left + g_app.sc(2), g_app.rcFrameList.top + g_app.sc(2),
	   (g_app.rcFrameList.right - g_app.rcFrameList.left) - g_app.sc(4),
	   (g_app.rcFrameList.bottom - g_app.rcFrameList.top) - g_app.sc(4));

	mv(g_app.btnUnpair, col2X, lTop + g_app.sc(38), col2W, g_app.sc(30));
	mv(g_app.btnRefresh, col2X, lTop + g_app.sc(76), col2W, g_app.sc(30));

	// Footer: y = 574 .. 604 (Feedback on left, uniform 30px buttons on right)
	int loginW = g_app.sc(112);
	int webW = g_app.sc(108);
	int updW = g_app.sc(124);
	int gap = g_app.sc(8);
	int updX = pad + w - updW;
	int webX = updX - gap - webW;
	int loginX = webX - gap - loginW;
	g_app.rcFeedback = {pad, g_app.sc(574), loginX - g_app.sc(10), g_app.sc(604)};
	mv(g_app.btnWebUiLogin, loginX, g_app.sc(574), loginW, g_app.sc(30));
	mv(g_app.btnWebUi, webX, g_app.sc(574), webW, g_app.sc(30));
	mv(g_app.btnUpdates, updX, g_app.sc(574), updW, g_app.sc(30));
}

void paintWindow(HWND hwnd, HDC hdc)
{
	RECT client = {};
	GetClientRect(hwnd, &client);

	HDC memDc = CreateCompatibleDC(hdc);
	HBITMAP bmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
	HGDIOBJ oldBmp = SelectObject(memDc, bmp);

	FillRect(memDc, &client, g_app.brushBg);
	SetBkMode(memDc, TRANSPARENT);

	int pad = g_app.sc(18);
	int w = client.right - pad * 2;

	// --- Header ---
	HGDIOBJ oldFont = SelectObject(memDc, g_app.fontTitle);
	SetTextColor(memDc, kColText);
	RECT titleRc = {pad, g_app.sc(12), pad + w, g_app.sc(38)};
	DrawTextW(memDc, trW(StrId::HeaderTitle).c_str(), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	SelectObject(memDc, g_app.fontSmall);
	SetTextColor(memDc, kColMuted);
	std::wstring subTxt = trFmtW(StrId::HeaderSubtitle, MOONLIGHT_SENDER_VERSION);
	RECT subRc = {pad, g_app.sc(38), pad + w, g_app.sc(56)};
	DrawTextW(memDc, subTxt.c_str(), -1, &subRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// --- Card 1: Sunshine Status, LAN IP & Continuous GPU Auto-Optimizer ---
	RECT statusCard = {pad, g_app.sc(66), pad + w, g_app.sc(212)};
	drawRoundedRect(memDc, statusCard, g_app.sc(10), kColCard, kColCardBorder, 1);

	COLORREF dotCol = kColAmber;
	std::wstring svcLabel = trW(StrId::SvcChecking);
	if (g_app.hasPolled) {
		if (g_app.lastPoll.reachable && !g_app.lastPoll.authRequired) {
			dotCol = kColGreen;
			svcLabel = trW(StrId::SvcReady);
		} else if (g_app.lastPoll.reachable && g_app.lastPoll.authRequired) {
			dotCol = kColAmber;
			svcLabel = trW(StrId::SvcRunningSignIn);
		} else if (g_app.svcState == SunshineServiceState::Starting) {
			dotCol = kColAmber;
			svcLabel = trW(StrId::SvcStarting);
		} else if (g_app.svcState == SunshineServiceState::Running) {
			dotCol = kColAmber;
			svcLabel = trW(StrId::SvcConnecting);
		} else if (g_app.svcState == SunshineServiceState::NotInstalled) {
			dotCol = kColRed;
			svcLabel = trW(StrId::SvcNotInstalled);
		} else {
			dotCol = kColRed;
			svcLabel = trW(StrId::SvcStopped);
		}
	}

	drawAntialiasedDot(memDc, static_cast<float>(statusCard.left + g_app.sc(21)),
			   static_cast<float>(statusCard.top + g_app.sc(22)), static_cast<float>(g_app.sc(5)), dotCol);

	SelectObject(memDc, g_app.fontSection);
	SetTextColor(memDc, kColText);
	RECT svcRc = {statusCard.left + g_app.sc(34), statusCard.top + g_app.sc(11), statusCard.right - g_app.sc(308),
		      statusCard.top + g_app.sc(33)};
	DrawTextW(memDc, svcLabel.c_str(), -1, &svcRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	SelectObject(memDc, g_app.fontBody);
	SetTextColor(memDc, g_app.gpu.primaryIsWifi ? kColAmber : kColMuted);
	const std::string &ipTag =
		(!g_app.settings.preferredLanIp.empty() && g_app.lanIp == g_app.settings.preferredLanIp &&
		 !g_app.lanAdapterName.empty())
			? g_app.lanAdapterName
			: g_app.pcName;
	std::wstring ipLine = trW(StrId::LanIpPrefix) + L"  " +
			      (g_app.lanIp.empty() ? trW(StrId::Detecting) : utf8ToWide(g_app.lanIp)) + L"  (" +
			      utf8ToWide(ipTag) + L")";
	if (g_app.gpu.primaryIsWifi) {
		ipLine += L"  " + trW(StrId::WifiHint);
	}
	RECT ipRc = {statusCard.left + g_app.sc(16), statusCard.top + g_app.sc(40), statusCard.right - g_app.sc(308),
		     statusCard.top + g_app.sc(62)};
	DrawTextW(memDc, ipLine.c_str(), -1, &ipRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// GPU + Optimization status line (always visible even on Wi-Fi)
	bool isOptForThisGpu = !SunshineApi::needsOptimization(g_app.settings, g_app.gpu);
	bool needSignIn = (computeCard2Mode() == Card2Mode::Login);
	SelectObject(memDc, g_app.fontSmall);
	SetTextColor(memDc, isOptForThisGpu ? kColGreen : kColMuted);
	std::wstring gpuSuffix = L"  " + (isOptForThisGpu ? trW(StrId::GpuOptimized)
							  : (needSignIn ? trW(StrId::GpuSignInToOpt)
									: trW(StrId::GpuClickOpt)));
	std::wstring gpuLine = trW(StrId::GpuPrefix) + L" " + utf8ToWide(g_app.gpu.name) + gpuSuffix;
	RECT gpuRc = {statusCard.left + g_app.sc(16), statusCard.top + g_app.sc(68), statusCard.right - g_app.sc(16),
		      statusCard.top + g_app.sc(86)};
	DrawTextW(memDc, gpuLine.c_str(), -1, &gpuRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// Subtle divider line inside Card 1
	HPEN divPen = CreatePen(PS_SOLID, 1, RGB(38, 42, 52));
	HGDIOBJ oDiv = SelectObject(memDc, divPen);
	MoveToEx(memDc, statusCard.left + g_app.sc(16), statusCard.top + g_app.sc(94), nullptr);
	LineTo(memDc, statusCard.right - g_app.sc(16), statusCard.top + g_app.sc(94));
	SelectObject(memDc, oDiv);
	DeleteObject(divPen);

	// --- Card 2: Live OBS Pairing / Sign-In / Service Guidance ---
	Card2Mode c2Mode = computeCard2Mode();
	bool hasPending = (c2Mode == Card2Mode::Pin);
	RECT pairCard = {pad, g_app.sc(224), pad + w, g_app.sc(410)};
	drawRoundedRect(memDc, pairCard, g_app.sc(10), kColCard, hasPending ? kColFocusBorder : kColCardBorder,
			hasPending ? 2 : 1);

	SelectObject(memDc, g_app.fontSection);
	SetTextColor(memDc, kColText);
	RECT pHeadRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(14), pairCard.right - g_app.sc(16),
			pairCard.top + g_app.sc(36)};

	auto drawInputFrame = [&](const RECT &fr, HWND editHwnd) {
		bool focused = (g_app.focusedEdit == editHwnd);
		drawRoundedRect(memDc, fr, g_app.sc(6), kColInputBg, focused ? kColFocusBorder : kColInputBorder, 1);
	};

	if (c2Mode == Card2Mode::Pin) {
		const auto &p = g_app.lastPoll.pendingPairings.back();
		std::wstring reqTitle =
			trFmtW(StrId::PairReqTitle, p.address.empty() ? tr(StrId::LanDevice) : p.address);
		DrawTextW(memDc, reqTitle.c_str(), -1, &pHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		SelectObject(memDc, g_app.fontBody);
		SetTextColor(memDc, kColMuted);
		RECT descRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(40), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(62)};
		DrawTextW(memDc, trW(StrId::PairReqDesc).c_str(), -1, &descRc,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

		SelectObject(memDc, g_app.fontSmall);
		RECT pinLbl = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(70), pairCard.left + g_app.sc(140),
			       pairCard.top + g_app.sc(86)};
		DrawTextW(memDc, trW(StrId::LblPin).c_str(), -1, &pinLbl, DT_LEFT | DT_SINGLELINE);

		RECT nameLbl = {pairCard.left + g_app.sc(152), pairCard.top + g_app.sc(70),
				pairCard.right - g_app.sc(16), pairCard.top + g_app.sc(86)};
		DrawTextW(memDc, trW(StrId::LblStreamingPcName).c_str(), -1, &nameLbl, DT_LEFT | DT_SINGLELINE);

		drawInputFrame(g_app.rcFramePin, g_app.editPin);
		drawInputFrame(g_app.rcFrameDevName, g_app.editDevName);
	} else if (c2Mode == Card2Mode::Login) {
		DrawTextW(memDc, trW(StrId::LoginTitle).c_str(), -1, &pHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT descRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(38), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(68)};
		DrawTextW(memDc, trW(StrId::LoginDesc).c_str(), -1, &descRc, DT_LEFT | DT_WORDBREAK);

		RECT uLbl = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(74), pairCard.left + g_app.sc(234),
			     pairCard.top + g_app.sc(90)};
		DrawTextW(memDc, trW(StrId::LblUsername).c_str(), -1, &uLbl, DT_LEFT | DT_SINGLELINE);

		RECT pLbl = {pairCard.left + g_app.sc(246), pairCard.top + g_app.sc(74), pairCard.right - g_app.sc(16),
			     pairCard.top + g_app.sc(90)};
		DrawTextW(memDc, trW(StrId::LblPassword).c_str(), -1, &pLbl, DT_LEFT | DT_SINGLELINE);

		drawInputFrame(g_app.rcFrameUser, g_app.editUser);
		drawInputFrame(g_app.rcFramePass, g_app.editPass);
	} else if (c2Mode == Card2Mode::NotInstalled) {
		DrawTextW(memDc, trW(StrId::NotInstalledTitle).c_str(), -1, &pHeadRc,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontBody);
		SetTextColor(memDc, kColAmber);
		RECT waitRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(48), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(74)};
		DrawTextW(memDc, trW(StrId::NotInstalledBody).c_str(), -1, &waitRc,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT guideRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(80), pairCard.right - g_app.sc(16),
				pairCard.top + g_app.sc(150)};
		DrawTextW(memDc, trW(StrId::NotInstalledGuideWin).c_str(), -1, &guideRc, DT_LEFT | DT_WORDBREAK);
	} else if (c2Mode == Card2Mode::Stopped) {
		DrawTextW(memDc, trW(StrId::StoppedTitle).c_str(), -1, &pHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontBody);
		SetTextColor(memDc, kColAmber);
		RECT waitRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(48), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(74)};
		DrawTextW(memDc, trW(StrId::StoppedBody).c_str(), -1, &waitRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT guideRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(80), pairCard.right - g_app.sc(16),
				pairCard.top + g_app.sc(150)};
		DrawTextW(memDc, trW(StrId::StoppedGuide).c_str(), -1, &guideRc, DT_LEFT | DT_WORDBREAK);
	} else if (c2Mode == Card2Mode::Checking) {
		DrawTextW(memDc, trW(StrId::WaitingTitle).c_str(), -1, &pHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontBody);
		SetTextColor(memDc, kColMuted);
		RECT waitRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(48), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(74)};
		DrawTextW(memDc, trW(StrId::CheckingConn).c_str(), -1, &waitRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	} else {
		DrawTextW(memDc, trW(StrId::WaitingTitle).c_str(), -1, &pHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontBody);
		SetTextColor(memDc, kColText);
		RECT waitRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(48), pairCard.right - g_app.sc(16),
			       pairCard.top + g_app.sc(72)};
		DrawTextW(memDc, trW(StrId::WaitingBody).c_str(), -1, &waitRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT guideRc = {pairCard.left + g_app.sc(16), pairCard.top + g_app.sc(80), pairCard.right - g_app.sc(16),
				pairCard.top + g_app.sc(156)};
		DrawTextW(memDc, trW(StrId::WaitingGuide).c_str(), -1, &guideRc, DT_LEFT | DT_WORDBREAK);
	}

	// --- Card 3: Paired Streaming PCs ---
	RECT listCard = {pad, g_app.sc(422), pad + w, g_app.sc(562)};
	drawRoundedRect(memDc, listCard, g_app.sc(10), kColCard, kColCardBorder, 1);

	SelectObject(memDc, g_app.fontSection);
	SetTextColor(memDc, kColText);
	RECT lHeadRc = {listCard.left + g_app.sc(16), listCard.top + g_app.sc(12), listCard.right - g_app.sc(16),
			listCard.top + g_app.sc(34)};
	std::wstring pairedHdr =
		trFmtW(StrId::PairedClientsHeader, std::to_string(g_app.lastPoll.pairedClients.size()));
	DrawTextW(memDc, pairedHdr.c_str(), -1, &lHeadRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	// Custom dark frame for paired list (and empty-state placeholder when 0 clients)
	drawRoundedRect(memDc, g_app.rcFrameList, g_app.sc(6), kColInputBg, kColInputBorder, 1);
	if (g_app.cachedClientLabels.empty()) {
		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, kColMuted);
		RECT emptyRc = {g_app.rcFrameList.left + g_app.sc(12), g_app.rcFrameList.top,
				g_app.rcFrameList.right - g_app.sc(12), g_app.rcFrameList.bottom};
		DrawTextW(memDc, trW(StrId::NoPairedClients).c_str(), -1, &emptyRc,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	}

	// --- Footer Feedback (Left) ---
	if (!g_app.feedbackText.empty()) {
		SelectObject(memDc, g_app.fontSmall);
		SetTextColor(memDc, g_app.feedbackIsError ? kColRed : (g_app.feedbackIsSuccess ? kColGreen : kColMuted));
		DrawTextW(memDc, utf8ToWide(g_app.feedbackText).c_str(), -1, &g_app.rcFeedback,
			  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	}

	SelectObject(memDc, oldFont);

	BitBlt(hdc, 0, 0, client.right, client.bottom, memDc, 0, 0, SRCCOPY);
	SelectObject(memDc, oldBmp);
	DeleteObject(bmp);
	DeleteDC(memDc);
}

void startPollThread()
{
	auto bridge = g_app.bridge;
	g_app.pollThread = std::thread([bridge]() {
		SunshineCredentials lastRejectedDiskCreds;
		while (!g_app.stopPolling.load()) {
			SunshineCredentials credsCopy;
			std::string preferredIpCopy;
			{
				std::lock_guard<std::mutex> lock(bridge->mutex);
				credsCopy = bridge->creds;
				preferredIpCopy = bridge->preferredLanIp;
			}
			auto svc = SunshineApi::queryServiceState();
			// Never send the Sunshine login (Basic Auth) to port 47990 unless SunshineService is actually running
			ApiPollResult poll;
			if (svc == SunshineServiceState::Running) {
				poll = SunshineApi::pollStatus(credsCopy);
				// If Sunshine rejected our in-memory creds (e.g., --setup-sunshine or --reset-sunshine
				// refreshed sender.dat while Sender was open), try reloading from disk once per distinct
				// on-disk credential pair without clobbering manual Sign In changes.
				if (poll.reachable && poll.authRequired) {
					SunshineCredentials diskCreds;
					if (SunshineApi::loadCredentials(diskCreds) && diskCreds.valid() &&
					    diskCreds != credsCopy && diskCreds != lastRejectedDiskCreds) {
						ApiPollResult retryPoll = SunshineApi::pollStatus(diskCreds);
						if (retryPoll.reachable && !retryPoll.authRequired) {
							{
								std::lock_guard<std::mutex> lock(bridge->mutex);
								if (bridge->creds == credsCopy) {
									bridge->creds = diskCreds;
								}
							}
							lastRejectedDiskCreds = SunshineCredentials{};
							poll = std::move(retryPoll);
						} else if (retryPoll.reachable && retryPoll.authRequired) {
							lastRejectedDiskCreds = diskCreds;
						}
					}
				}
			} else {
				poll.reachable = false;
				poll.errorMessage = "Sunshine service is not running.";
			}
			bool isWifi = false;
			std::string adapterName;
			auto ip = SunshineApi::resolveSelectedLanIp(preferredIpCopy, &isWifi, &adapterName);

			bool pairingPending = !poll.pendingPairings.empty();
			bool authRequired = poll.authRequired;

			auto *payload =
				new PollPayload{svc, std::move(poll), std::move(ip), isWifi, std::move(adapterName)};
			if (g_app.stopPolling.load() ||
			    !bridge->post(WM_APP_POLL_RESULT, 0, reinterpret_cast<LPARAM>(payload))) {
				delete payload;
			}

			HWND hwnd = g_app.hwnd;
			bool isVisible = (hwnd != nullptr && IsWindowVisible(hwnd) && !IsIconic(hwnd));
			int pollIntervalMs = (isVisible || pairingPending || authRequired) ? 1500 : 4000;

			std::unique_lock<std::mutex> lk(g_app.pollCvMutex);
			g_app.pollCv.wait_for(lk, std::chrono::milliseconds(pollIntervalMs), []() {
				return g_app.stopPolling.load() || g_app.pollNowRequested;
			});
			g_app.pollNowRequested = false;
		}
	});
}

void onPairClicked()
{
	if (g_app.busyAction || g_app.activePairingId.empty())
		return;
	std::string pin = getEditTextUtf8(g_app.editPin);
	bool allDigits = (pin.size() == 4) &&
			 std::all_of(pin.begin(), pin.end(),
				     [](unsigned char c) { return std::isdigit(c) != 0; });
	if (!allDigits) {
		setFeedback(tr(StrId::MsgEnterValidPin), true, false);
		SetFocus(g_app.editPin);
		return;
	}
	std::string devName = getEditTextUtf8(g_app.editDevName);
	if (devName.empty())
		devName = "OBS Studio";

	g_app.busyAction = true;
	setFeedback(tr(StrId::MsgPairing), false, false, false);
	updateControlsVisibility();

	std::string activeId = g_app.activePairingId;
	std::string activeAddr = g_app.activePairingAddress;
	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}

	std::thread([bridge, credsCopy, activeId, activeAddr, pin, devName]() {
		std::vector<PendingPairing> fresh;
		bool authReq = false;
		std::string err;
		if (!SunshineApi::getPendingPairings(credsCopy, fresh, authReq, err)) {
			auto *res = new ActionMessage{false, err.empty() ? tr(StrId::MsgReachFailed) : err, false, false};
			if (!bridge->post(WM_APP_ACTION_RESULT, 1, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
			return;
		}
		if (fresh.empty()) {
			auto *res = new ActionMessage{false, tr(StrId::MsgPairExpired), false, false};
			if (!bridge->post(WM_APP_ACTION_RESULT, 1, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
			return;
		}

		// Pick the newest pending request matching the same IP address so OBS retries succeed cleanly
		// without ever cross-submitting a PIN to a different device on the LAN.
		std::string targetId;
		std::string targetAddr;
		if (!activeAddr.empty()) {
			for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
				if (it->address == activeAddr) {
					targetId = it->id;
					targetAddr = it->address;
					break;
				}
			}
			if (targetId.empty()) {
				for (const auto &e : fresh) {
					if (e.id == activeId) {
						targetId = e.id;
						targetAddr = e.address;
						break;
					}
				}
			}
			if (targetId.empty()) {
				auto *res = new ActionMessage{false, tr(StrId::MsgPairExpiredNew), false, false};
				if (!bridge->post(WM_APP_ACTION_RESULT, 1, reinterpret_cast<LPARAM>(res))) {
					delete res;
				}
				return;
			}
		} else {
			for (const auto &e : fresh) {
				if (e.id == activeId) {
					targetId = e.id;
					targetAddr = e.address;
					break;
				}
			}
			if (targetId.empty()) {
				targetId = fresh.back().id;
				targetAddr = fresh.back().address;
			}
		}

		bool ok = SunshineApi::submitPin(credsCopy, targetId, pin, devName, err);
		if (ok && !targetAddr.empty()) {
			// Best-effort cleanup of older stale pairing entries from the exact same IP so zombie
			// PIN prompts do not immediately reappear after a successful pair.
			for (const auto &e : fresh) {
				if (e.id != targetId && e.address == targetAddr) {
					std::string ignoreErr;
					SunshineApi::cancelPairing(credsCopy, e.id, ignoreErr);
				}
			}
		}

		auto *res = new ActionMessage{ok, ok ? tr(StrId::MsgPairedOk) : err, false, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 1, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void onCancelPairingClicked()
{
	if (g_app.busyAction || g_app.activePairingId.empty())
		return;
	g_app.busyAction = true;
	setFeedback(tr(StrId::MsgCancellingPair), false, false, false);
	updateControlsVisibility();

	std::string activeId = g_app.activePairingId;
	std::string activeAddr = g_app.activePairingAddress;
	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}
	std::thread([bridge, credsCopy, activeId, activeAddr]() {
		std::vector<PendingPairing> fresh;
		bool authReq = false;
		std::string fetchErr;
		bool gotFresh = SunshineApi::getPendingPairings(credsCopy, fresh, authReq, fetchErr);

		std::string err;
		bool ok = SunshineApi::cancelPairing(credsCopy, activeId, err);
		if (gotFresh && !activeAddr.empty()) {
			for (const auto &e : fresh) {
				if (e.id != activeId && e.address == activeAddr) {
					std::string ignoreErr;
					if (SunshineApi::cancelPairing(credsCopy, e.id, ignoreErr)) {
						ok = true;
					}
				}
			}
		}
		auto *res = new ActionMessage{ok, ok ? tr(StrId::MsgPairCancelled) : err, false, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 1, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void onLoginClicked()
{
	if (g_app.busyAction)
		return;
	SunshineCredentials newCreds;
	newCreds.username = getEditTextUtf8(g_app.editUser);
	newCreds.password = getEditTextUtf8(g_app.editPass);
	if (!newCreds.valid()) {
		setFeedback(tr(StrId::MsgEnterLogin), true, false);
		SetFocus(newCreds.username.empty() ? g_app.editUser : g_app.editPass);
		return;
	}
	g_app.busyAction = true;
	setFeedback(tr(StrId::MsgCheckingLogin), false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	std::thread([bridge, newCreds]() {
		std::string err;
		bool ok = SunshineApi::testCredentials(newCreds, err);
		if (ok) {
			std::string saveErr;
			SunshineApi::saveCredentials(newCreds, false, saveErr);
			{
				std::lock_guard<std::mutex> lock(bridge->mutex);
				bridge->creds = newCreds;
			}
		}
		auto *res = new ActionMessage{ok, ok ? tr(StrId::MsgSignedIn) : err, false, ok, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void onResetSunshineLoginClicked()
{
	if (g_app.busyAction)
		return;
	int choice = IDNO;
	{
		ModalScope modalGuard;
		choice = MessageBoxW(g_app.hwnd, trW(StrId::MsgResetConfirm).c_str(), trW(StrId::MsgResetTitle).c_str(),
				     MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
	}
	if (choice != IDYES) {
		return;
	}

	// Clear current non-elevated user's cached DPAPI credentials first so we never load stale creds after reset
	SunshineApi::clearLocalSenderData();
	auto bridge = g_app.bridge;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		bridge->creds = SunshineCredentials{};
	}

	g_app.busyAction = true;
	setFeedback(tr(StrId::MsgResetting), false, false, false);
	updateControlsVisibility();

	std::thread([bridge]() {
		std::string log;
		if (SunshineApi::resetSunshineLoginAndConfig(log)) {
			auto *res = new ActionMessage{true, log, true, true, true};
			if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
		} else {
			bridge->post(WM_APP_RESET_NEED_UAC, 0, 0);
		}
	}).detach();
}

void launchElevatedResetSunshine()
{
	wchar_t selfPath[MAX_PATH * 2] = {};
	GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(sizeof(selfPath) / sizeof(wchar_t)));
	SHELLEXECUTEINFOW sei = {};
	sei.cbSize = sizeof(sei);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS;
	sei.hwnd = g_app.hwnd;
	sei.lpVerb = L"runas";
	sei.lpFile = selfPath;
	sei.lpParameters = L"--reset-sunshine";
	sei.nShow = SW_HIDE;
	auto bridge = g_app.bridge;
	if (ShellExecuteExW(&sei) && sei.hProcess) {
		std::thread([bridge, hProc = sei.hProcess]() {
			WaitForSingleObject(hProc, 30000);
			DWORD code = 1;
			GetExitCodeProcess(hProc, &code);
			CloseHandle(hProc);
			auto *res = new ActionMessage{code == 0,
						      code == 0 ? tr(StrId::MsgResetDone) : tr(StrId::MsgResetFailed),
						      code == 0, code == 0, code == 0};
			if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
		}).detach();
	} else {
		g_app.busyAction = false;
		setFeedback(tr(StrId::MsgAdminCancelled), true, false);
		updateControlsVisibility();
	}
}

void onUnpairClicked()
{
	if (g_app.busyAction)
		return;
	int sel = static_cast<int>(SendMessageW(g_app.listClients, LB_GETCURSEL, 0, 0));
	if (sel < 0 || sel >= static_cast<int>(g_app.cachedClientUuids.size())) {
		setFeedback(tr(StrId::MsgSelectClientFirst), true, false);
		return;
	}
	std::string uuid = g_app.cachedClientUuids[static_cast<size_t>(sel)];
	std::string name = (sel < static_cast<int>(g_app.cachedClientLabels.size()))
				   ? g_app.cachedClientLabels[static_cast<size_t>(sel)]
				   : uuid;
	std::string displayStr = name.empty() ? uuid : name;
	std::wstring prompt = trFmtW(StrId::MsgUnpairConfirm, displayStr);
	int choice = IDNO;
	{
		ModalScope modalGuard;
		choice = MessageBoxW(g_app.hwnd, prompt.c_str(), trW(StrId::MsgUnpairTitle).c_str(),
				     MB_YESNO | MB_ICONQUESTION);
	}
	if (choice != IDYES) {
		return;
	}

	g_app.busyAction = true;
	setFeedback(trFmt(StrId::MsgUnpairing, displayStr), false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	SunshineCredentials credsCopy;
	{
		std::lock_guard<std::mutex> lock(bridge->mutex);
		credsCopy = bridge->creds;
	}
	std::thread([bridge, credsCopy, uuid]() {
		std::string err;
		bool ok = SunshineApi::unpairClient(credsCopy, uuid, err);
		auto *res = new ActionMessage{ok, ok ? tr(StrId::MsgUnpaired) : err, false, false};
		if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
			delete res;
		}
	}).detach();
}

void onRestartServiceClicked()
{
	if (g_app.busyAction)
		return;
	g_app.busyAction = true;
	setFeedback(tr(StrId::MsgRestartingSvc), false, false, false);
	updateControlsVisibility();

	auto bridge = g_app.bridge;
	std::thread([bridge]() {
		std::string err;
		if (SunshineApi::startOrRestartService(true, err)) {
			auto *res = new ActionMessage{true, tr(StrId::MsgSvcRunning), false, false};
			if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
		} else {
			bridge->post(WM_APP_RESTART_NEED_UAC, 0, 0);
		}
	}).detach();
}

void launchElevatedServiceRestart()
{
	wchar_t selfPath[MAX_PATH * 2] = {};
	GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(sizeof(selfPath) / sizeof(wchar_t)));
	SHELLEXECUTEINFOW sei = {};
	sei.cbSize = sizeof(sei);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS;
	sei.hwnd = g_app.hwnd;
	sei.lpVerb = L"runas";
	sei.lpFile = selfPath;
	sei.lpParameters = L"--restart-service";
	sei.nShow = SW_HIDE;
	auto bridge = g_app.bridge;
	if (ShellExecuteExW(&sei) && sei.hProcess) {
		std::thread([bridge, hProc = sei.hProcess]() {
			WaitForSingleObject(hProc, 15000);
			DWORD code = 1;
			GetExitCodeProcess(hProc, &code);
			CloseHandle(hProc);
			auto *res = new ActionMessage{
				code == 0, code == 0 ? tr(StrId::MsgSvcRestarted) : tr(StrId::MsgSvcStartFailed),
				false, false};
			if (!bridge->post(WM_APP_ACTION_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
				delete res;
			}
		}).detach();
	} else {
		g_app.busyAction = false;
		setFeedback(tr(StrId::MsgAdminCancelled), true, false);
		updateControlsVisibility();
	}
}

struct UpdateCheckPayload {
	moonlight_obs::UpdateCheckResult result;
	bool silentStartup = false;
};

void startUpdateCheckAsync(bool silentStartup)
{
	if (g_app.checkingUpdates)
		return;
	g_app.checkingUpdates = true;
	EnableWindow(g_app.btnUpdates, FALSE);
	if (!silentStartup) {
		setFeedback(tr(StrId::MsgCheckingUpdates), false, false, false);
	}

	auto bridge = g_app.bridge;
	std::thread([bridge, silentStartup]() {
		auto *payload = new UpdateCheckPayload{
			moonlight_obs::UpdateChecker::checkForUpdates(MOONLIGHT_SENDER_VERSION), silentStartup};
		if (!bridge->post(WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(payload))) {
			delete payload;
		}
	}).detach();
}

void onCheckUpdatesClicked()
{
	startUpdateCheckAsync(false);
}

HWND createDarkButton(HWND parent, const wchar_t *text, int id)
{
	HWND btn = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10,
				   parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
	WNDPROC prev = reinterpret_cast<WNDPROC>(
		SetWindowLongPtrW(btn, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(DarkBtnSubclassProc)));
	if (!g_origBtnProc)
		g_origBtnProc = prev;
	return btn;
}

HWND createDarkEdit(HWND parent, const wchar_t *text, const wchar_t *cueBanner, int id, DWORD extraStyle, HFONT font)
{
	HWND ed = CreateWindowExW(0, L"EDIT", text, WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle, 0, 0, 10, 10,
				  parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
	SendMessageW(ed, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
	if (cueBanner && cueBanner[0] != L'\0') {
		SendMessageW(ed, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cueBanner));
	}
	WNDPROC prev = reinterpret_cast<WNDPROC>(
		SetWindowLongPtrW(ed, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EnterSubmitEditProc)));
	if (!g_origEditProc)
		g_origEditProc = prev;
	return ed;
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CREATE: {
		g_app.hwnd = hwnd;
		{
			std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
			g_app.bridge->hwnd = hwnd;
			g_app.bridge->alive = true;
		}
		g_app.dpi = static_cast<int>(GetDpiForWindow(hwnd));
		if (g_app.dpi <= 0)
			g_app.dpi = 96;

		BOOL dark = TRUE;
		DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

		g_app.brushBg = CreateSolidBrush(kColBg);
		g_app.brushCard = CreateSolidBrush(kColCard);
		g_app.brushInput = CreateSolidBrush(kColInputBg);

		recreateFonts();

		// Size window accurately to this monitor's DPI and clamp to work area
		int winW = g_app.sc(736);
		int winH = g_app.sc(618);
		DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
		RECT adj = {0, 0, winW, winH};
		AdjustWindowRectExForDpi(&adj, style, FALSE, 0, static_cast<UINT>(g_app.dpi));
		int totalW = adj.right - adj.left;
		int totalH = adj.bottom - adj.top;

		RECT work = {};
		SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
		int workW = work.right - work.left;
		int workH = work.bottom - work.top;
		if (totalH > workH - 20)
			totalH = workH - 20;
		int px = work.left + std::max(0, (workW - totalW) / 2);
		int py = work.top + std::max(0, (workH - totalH) / 2);
		SetWindowPos(hwnd, nullptr, px, py, totalW, totalH, SWP_NOZORDER | SWP_NOACTIVATE);

		// Card 1 controls
		g_app.btnCopyIp = createDarkButton(hwnd, trW(StrId::BtnCopyIp).c_str(), IDC_BTN_COPY_IP);
		g_app.btnRestartSvc = createDarkButton(hwnd, trW(StrId::BtnRestartSunshine).c_str(), IDC_BTN_RESTART_SVC);
		g_app.chkAutoOpt = createDarkButton(hwnd, trW(StrId::ChkAutoOpt).c_str(), IDC_CHK_AUTO_OPT);
		g_app.btnOptimize = createDarkButton(hwnd, trW(StrId::BtnOptimizeNow).c_str(), IDC_BTN_OPTIMIZE);
		g_app.btnAdvanced = createDarkButton(hwnd, trW(StrId::BtnAdvanced).c_str(), IDC_BTN_ADVANCED);

		// Card 2 pairing controls
		g_app.editPin = createDarkEdit(hwnd, L"", L"0000", IDC_EDIT_PIN, ES_NUMBER | ES_CENTER, g_app.fontPin);
		SendMessageW(g_app.editPin, EM_SETLIMITTEXT, 4, 0);
		g_app.editDevName = createDarkEdit(hwnd, L"OBS Studio", trW(StrId::CueStreamingPcName).c_str(),
						   IDC_EDIT_DEVNAME, 0, g_app.fontBody);
		g_app.btnPair = createDarkButton(hwnd, trW(StrId::BtnPairNow).c_str(), IDC_BTN_PAIR);
		g_app.btnCancelPair = createDarkButton(hwnd, trW(StrId::BtnCancel).c_str(), IDC_BTN_CANCEL_PAIR);

		// Card 2 existing Sunshine login controls
		g_app.editUser =
			createDarkEdit(hwnd, L"", trW(StrId::CueUsername).c_str(), IDC_EDIT_USER, 0, g_app.fontBody);
		g_app.editPass = createDarkEdit(hwnd, L"", trW(StrId::CuePassword).c_str(), IDC_EDIT_PASS, ES_PASSWORD,
						g_app.fontBody);
		g_app.btnLogin = createDarkButton(hwnd, trW(StrId::BtnSignIn).c_str(), IDC_BTN_LOGIN);
		g_app.btnResetLogin = createDarkButton(hwnd, trW(StrId::BtnResetLogin).c_str(), IDC_BTN_RESET_LOGIN);

		// Card 3 paired clients owner-draw dark listbox
		g_app.listClients = CreateWindowExW(
			0, L"LISTBOX", nullptr,
			WS_CHILD | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED |
				LBS_HASSTRINGS,
			0, 0, 10, 10, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST_CLIENTS)), nullptr,
			nullptr);
		SendMessageW(g_app.listClients, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fontBody), TRUE);
		SendMessageW(g_app.listClients, LB_SETITEMHEIGHT, 0, g_app.sc(24));
		SetWindowTheme(g_app.listClients, L"DarkMode_Explorer", nullptr);

		g_app.btnUnpair = createDarkButton(hwnd, trW(StrId::BtnUnpair).c_str(), IDC_BTN_UNPAIR);
		g_app.btnRefresh = createDarkButton(hwnd, trW(StrId::BtnRefresh).c_str(), IDC_BTN_REFRESH);

		// Footer buttons
		g_app.btnWebUiLogin = createDarkButton(hwnd, trW(StrId::BtnWebUiLogin).c_str(), IDC_BTN_WEBUI_LOGIN);
		g_app.btnWebUi = createDarkButton(hwnd, trW(StrId::BtnOpenWebUi).c_str(), IDC_BTN_WEBUI);
		g_app.btnUpdates = createDarkButton(hwnd, trW(StrId::BtnCheckUpdates).c_str(), IDC_BTN_UPDATES);

		layoutControls();
		updateControlsVisibility(true);
		startPollThread();
		if (g_app.settings.checkUpdatesOnStartup) {
			SetTimer(hwnd, IDT_STARTUP_UPDATE, 1500, nullptr);
		}
		return 0;
	}

	case WM_ACTIVATE: {
		if (LOWORD(wp) != WA_INACTIVE) {
			triggerImmediatePoll();
		}
		return 0;
	}

	case WM_DPICHANGED: {
		g_app.dpi = HIWORD(wp);
		if (g_app.dpi <= 0)
			g_app.dpi = 96;
		auto *suggested = reinterpret_cast<const RECT *>(lp);
		recreateFonts();
		if (suggested) {
			SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
				     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
		}
		layoutControls();
		InvalidateRect(hwnd, nullptr, FALSE);
		return 0;
	}

	case WM_MEASUREITEM: {
		auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
		if (mis && mis->CtlID == IDC_LIST_CLIENTS) {
			mis->itemHeight = static_cast<UINT>(g_app.sc(24));
			return TRUE;
		}
		break;
	}

	case WM_DRAWITEM: {
		auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
		if (dis && dis->CtlType == ODT_BUTTON) {
			drawOwnerButton(dis);
			return TRUE;
		}
		if (dis && dis->CtlType == ODT_LISTBOX && dis->CtlID == IDC_LIST_CLIENTS) {
			drawOwnerListItem(dis);
			return TRUE;
		}
		break;
	}

	case WM_CTLCOLOREDIT:
	case WM_CTLCOLORLISTBOX: {
		HDC hdc = reinterpret_cast<HDC>(wp);
		SetTextColor(hdc, kColText);
		SetBkColor(hdc, kColInputBg);
		return reinterpret_cast<LRESULT>(g_app.brushInput);
	}

	case WM_TIMER: {
		if (wp == IDT_FEEDBACK_CLEAR) {
			clearFeedback();
			return 0;
		}
		if (wp == IDT_STARTUP_UPDATE) {
			KillTimer(hwnd, IDT_STARTUP_UPDATE);
			if (g_app.settings.checkUpdatesOnStartup) {
				startUpdateCheckAsync(true);
			}
			return 0;
		}
		break;
	}

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT: {
		PAINTSTRUCT ps = {};
		HDC hdc = BeginPaint(hwnd, &ps);
		paintWindow(hwnd, hdc);
		EndPaint(hwnd, &ps);
		return 0;
	}

	case WM_COMMAND: {
		int id = LOWORD(wp);
		int code = HIWORD(wp);
		HWND ctrl = reinterpret_cast<HWND>(lp);

		if (id == IDOK) {
			Card2Mode m = computeCard2Mode();
			if (m == Card2Mode::Pin)
				onPairClicked();
			else if (m == Card2Mode::Login)
				onLoginClicked();
			return 0;
		}
		if (id == IDCANCEL) {
			if (computeCard2Mode() == Card2Mode::Pin)
				onCancelPairingClicked();
			return 0;
		}

		if (id == IDC_LIST_CLIENTS && code == LBN_SELCHANGE) {
			updateUnpairButtonState();
			return 0;
		}

		if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
			g_app.focusedEdit = (code == EN_SETFOCUS) ? ctrl : nullptr;
			const RECT *frame = nullptr;
			if (id == IDC_EDIT_PIN)
				frame = &g_app.rcFramePin;
			else if (id == IDC_EDIT_DEVNAME)
				frame = &g_app.rcFrameDevName;
			else if (id == IDC_EDIT_USER)
				frame = &g_app.rcFrameUser;
			else if (id == IDC_EDIT_PASS)
				frame = &g_app.rcFramePass;
			if (frame) {
				InvalidateRect(hwnd, frame, FALSE);
			}
			return 0;
		}

		if (code == BN_CLICKED) {
			switch (id) {
			case IDC_BTN_COPY_IP:
				if (g_app.lanIp.empty()) {
					setFeedback(tr(StrId::MsgNoLanIp), true, false);
				} else {
					copyTextToClipboard(hwnd, g_app.lanIp);
					setFeedback(trFmt(StrId::MsgCopiedIp, g_app.lanIp), false, true);
				}
				break;
			case IDC_BTN_RESTART_SVC:
				onRestartServiceClicked();
				break;
			case IDC_CHK_AUTO_OPT:
				g_app.settings.autoOptimize = !g_app.settings.autoOptimize;
				SunshineApi::saveSettings(g_app.settings);
				SunshineApi::setAutoTuneStartupEntry(g_app.settings.autoOptimize);
				setFeedback(g_app.settings.autoOptimize ? tr(StrId::MsgAutoOptOn)
									: tr(StrId::MsgAutoOptOff),
					    false, g_app.settings.autoOptimize);
				InvalidateRect(g_app.chkAutoOpt, nullptr, FALSE);
				break;
			case IDC_BTN_OPTIMIZE:
				runOptimizeAsync(g_app.settings.encoderPreset, trFmt(StrId::MsgOptimizing, g_app.gpu.name));
				break;
			case IDC_BTN_ADVANCED:
				showAdvancedDialog();
				break;
			case IDC_BTN_PAIR:
				onPairClicked();
				break;
			case IDC_BTN_CANCEL_PAIR:
				onCancelPairingClicked();
				break;
			case IDC_BTN_LOGIN:
				onLoginClicked();
				break;
			case IDC_BTN_RESET_LOGIN:
				onResetSunshineLoginClicked();
				break;
			case IDC_BTN_UNPAIR:
				onUnpairClicked();
				break;
			case IDC_BTN_REFRESH:
				setFeedback(tr(StrId::MsgRefreshing), false, false);
				triggerImmediatePoll();
				break;
			case IDC_BTN_WEBUI_LOGIN:
				showWebUiLoginDialog();
				break;
			case IDC_BTN_WEBUI:
				ShellExecuteW(hwnd, L"open", L"https://localhost:47990", nullptr, nullptr, SW_SHOWNORMAL);
				break;
			case IDC_BTN_UPDATES:
				onCheckUpdatesClicked();
				break;
			}
		}
		return 0;
	}

	case WM_APP_POLL_RESULT: {
		auto *p = reinterpret_cast<PollPayload *>(lp);
		if (p) {
			bool visualChanged = (!g_app.hasPolled || g_app.svcState != p->svc ||
					      g_app.lastPoll.reachable != p->poll.reachable ||
					      g_app.lastPoll.authRequired != p->poll.authRequired ||
					      g_app.lanIp != p->ip || g_app.lanAdapterName != p->adapterName ||
					      g_app.gpu.primaryIsWifi != p->isWifi ||
					      g_app.lastPoll.pendingPairings.size() != p->poll.pendingPairings.size() ||
					      g_app.lastPoll.pairedClients.size() != p->poll.pairedClients.size());
			if (!visualChanged && !p->poll.pendingPairings.empty() && !g_app.lastPoll.pendingPairings.empty()) {
				const auto &newBack = p->poll.pendingPairings.back();
				const auto &oldBack = g_app.lastPoll.pendingPairings.back();
				if (newBack.id != oldBack.id || newBack.address != oldBack.address) {
					visualChanged = true;
				}
			}

			g_app.hasPolled = true;
			g_app.svcState = p->svc;
			g_app.lastPoll = std::move(p->poll);
			g_app.lanIp = std::move(p->ip);
			g_app.lanAdapterName = std::move(p->adapterName);
			g_app.gpu.primaryIsWifi = p->isWifi;
			delete p;

			// Continuous GPU swap or tuning-profile revision auto-optimization when connected & authenticated
			if (g_app.settings.autoOptimize && !g_app.autoOptimizedThisRun && !g_app.busyAction &&
			    g_app.lastPoll.reachable && !g_app.lastPoll.authRequired &&
			    SunshineApi::needsOptimization(g_app.settings, g_app.gpu)) {
				g_app.autoOptimizedThisRun = true;
				bool sameGpu = (!g_app.settings.lastOptimizedGpuFingerprint.empty() &&
						g_app.settings.lastOptimizedGpuFingerprint == g_app.gpu.fingerprint);
				runOptimizeAsync(g_app.settings.encoderPreset,
						 trFmt(sameGpu ? StrId::MsgUpdatingTuning : StrId::MsgNewGpuOpt,
						       g_app.gpu.name));
				return 0;
			}

			if (!g_app.lastPoll.pendingPairings.empty()) {
				const auto &latest = g_app.lastPoll.pendingPairings.back();
				const std::string &newId = latest.id;
				g_app.activePairingId = newId;
				g_app.activePairingAddress = latest.address;
				if (newId != g_app.lastAnnouncedPairingId) {
					g_app.lastAnnouncedPairingId = newId;
					SetWindowTextW(g_app.editPin, L"");
					clearFeedback();
					if (GetForegroundWindow() != hwnd) {
						FLASHWINFO fwi = {};
						fwi.cbSize = sizeof(fwi);
						fwi.hwnd = hwnd;
						fwi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
						fwi.uCount = 3;
						FlashWindowEx(&fwi);
					}
					updateControlsVisibility(true);
					SetFocus(g_app.editPin);
					return 0;
				}
			} else {
				g_app.activePairingId.clear();
				g_app.activePairingAddress.clear();
				g_app.lastAnnouncedPairingId.clear();
			}

			Card2Mode nextMode = computeCard2Mode();
			if (nextMode != g_app.lastCard2Mode && (g_app.feedbackIsError || nextMode == Card2Mode::Pin)) {
				clearFeedback();
			}
			updateControlsVisibility(visualChanged);
			if (g_app.pendingUpdateDialog && g_app.modalDepth == 0 && nextMode != Card2Mode::Pin &&
			    nextMode != Card2Mode::Login) {
				PostMessageW(hwnd, WM_APP_DRAIN_PENDING_UPDATE, 0, 0);
			}
		}
		return 0;
	}

	case WM_APP_RESTART_NEED_UAC:
		launchElevatedServiceRestart();
		return 0;

	case WM_APP_RESET_NEED_UAC:
		launchElevatedResetSunshine();
		return 0;

	case WM_APP_ACTION_RESULT: {
		auto *res = reinterpret_cast<ActionMessage *>(lp);
		g_app.busyAction = false;
		if (res) {
			if (wp == 1 && res->ok) {
				SetWindowTextW(g_app.editPin, L"");
			}
			if (res->clearPass) {
				SetWindowTextW(g_app.editPass, L"");
			}
			if (res->reloadCreds) {
				SetWindowTextW(g_app.editUser, L"");
				SunshineCredentials reloaded;
				if (SunshineApi::loadCredentials(reloaded)) {
					std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
					g_app.bridge->creds = std::move(reloaded);
				}
			}
			if (res->updateOptState) {
				SenderSettings disk = SunshineApi::loadSettings();
				g_app.settings.lastOptimizedGpuFingerprint = disk.lastOptimizedGpuFingerprint;
				g_app.settings.lastOptimizedConfigRevision = disk.lastOptimizedConfigRevision;
				if (res->reloadCreds) {
					g_app.settings.preferredLanIp = disk.preferredLanIp;
					{
						std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
						g_app.bridge->preferredLanIp = disk.preferredLanIp;
					}
					g_app.lanIp = SunshineApi::resolveSelectedLanIp(
						g_app.settings.preferredLanIp, &g_app.gpu.primaryIsWifi,
						&g_app.lanAdapterName);
				}
			}
			setFeedback(res->text, !res->ok, res->ok);
			delete res;
		}
		updateControlsVisibility(true);
		triggerImmediatePoll();
		return 0;
	}

	case WM_APP_UPDATE_RESULT: {
		g_app.checkingUpdates = false;
		EnableWindow(g_app.btnUpdates, TRUE);
		auto *payload = reinterpret_cast<UpdateCheckPayload *>(lp);
		if (payload) {
			const auto &res = payload->result;
			const bool silentStartup = payload->silentStartup;
			if (res.status == moonlight_obs::UpdateCheckStatus::UpdateAvailable) {
				bool shouldShow = !silentStartup ||
						  moonlight_obs::UpdateChecker::shouldPromptOnStartup(
							  MOONLIGHT_SENDER_VERSION, res.latest.version,
							  g_app.settings.dismissedUpdateVersion);
				if (shouldShow) {
					setFeedback(trFmt(StrId::MsgUpdateAvailShort, res.latest.version), false, true);
					Card2Mode mode = computeCard2Mode();
					bool deferForInput =
						silentStartup && (mode == Card2Mode::Pin || mode == Card2Mode::Login);
					if (g_app.modalDepth == 0 && IsWindowEnabled(hwnd) && !deferForInput) {
						showSenderUpdateDialog(res.latest, silentStartup);
					} else {
						g_app.pendingUpdateDialog = true;
						g_app.pendingUpdateRelease = res.latest;
						g_app.pendingUpdateFromStartup = silentStartup;
					}
				}
			} else if (!silentStartup) {
				if (res.status == moonlight_obs::UpdateCheckStatus::UpToDate) {
					setFeedback(trFmt(StrId::MsgUpToDate, MOONLIGHT_SENDER_VERSION), false, true);
				} else {
					setFeedback(trFmt(StrId::MsgUpdateFailed, res.errorMessage), true, false);
				}
			}
			delete payload;
		}
		return 0;
	}

	case WM_APP_DRAIN_PENDING_UPDATE: {
		if (g_app.pendingUpdateDialog && g_app.modalDepth == 0 && IsWindowEnabled(hwnd)) {
			Card2Mode mode = computeCard2Mode();
			if (g_app.pendingUpdateFromStartup && (mode == Card2Mode::Pin || mode == Card2Mode::Login)) {
				return 0;
			}
			g_app.pendingUpdateDialog = false;
			moonlight_obs::ReleaseInfo rel = g_app.pendingUpdateRelease;
			bool fromStartup = g_app.pendingUpdateFromStartup;
			showSenderUpdateDialog(rel, fromStartup);
		}
		return 0;
	}

	case WM_DESTROY: {
		KillTimer(hwnd, IDT_FEEDBACK_CLEAR);
		KillTimer(hwnd, IDT_STARTUP_UPDATE);
		{
			std::lock_guard<std::mutex> lock(g_app.bridge->mutex);
			g_app.bridge->alive = false;
			g_app.bridge->hwnd = nullptr;
		}
		g_app.stopPolling.store(true);
		g_app.pollCv.notify_all();
		if (g_app.pollThread.joinable()) {
			g_app.pollThread.join();
		}
		DeleteObject(g_app.fontTitle);
		DeleteObject(g_app.fontSection);
		DeleteObject(g_app.fontBody);
		DeleteObject(g_app.fontSmall);
		DeleteObject(g_app.fontPin);
		DeleteObject(g_app.brushBg);
		DeleteObject(g_app.brushCard);
		DeleteObject(g_app.brushInput);
		PostQuitMessage(0);
		return 0;
	}
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow)
{
	std::wstring cmd = lpCmdLine ? lpCmdLine : L"";
	std::string langOverride;
	size_t langPos = cmd.find(L"--lang=");
	if (langPos != std::wstring::npos) {
		size_t start = langPos + 7;
		size_t end = cmd.find_first_of(L" \t\"", start);
		langOverride = wideToUtf8(cmd.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
	}
	initSenderLanguage(langOverride);

	if (cmd.find(L"--setup-sunshine") != std::wstring::npos) {
		std::string log;
		bool ok = SunshineApi::setupSunshineForDualPc(log);
		return ok ? 0 : 1;
	}
	if (cmd.find(L"--auto-tune") != std::wstring::npos) {
		std::string log;
		bool ok = SunshineApi::runSilentAutoTuneIfNeeded(log);
		return ok ? 0 : 1;
	}
	if (cmd.find(L"--restart-service") != std::wstring::npos) {
		std::string err;
		bool ok = SunshineApi::startOrRestartService(true, err);
		return ok ? 0 : 1;
	}
	if (cmd.find(L"--reset-sunshine") != std::wstring::npos) {
		std::string log;
		bool ok = SunshineApi::resetSunshineLoginAndConfig(log);
		return ok ? 0 : 1;
	}
	if (cmd.find(L"--uninstall-cleanup") != std::wstring::npos) {
		return SunshineApi::uninstallProgramDataCleanup() ? 0 : 1;
	}

	HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\ParagonTweaks_MoonlightOBSSender_SingleInstance");
	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		HWND existing = FindWindowW(L"MoonlightOBSSenderWnd", nullptr);
		if (existing) {
			ShowWindow(existing, SW_RESTORE);
			SetForegroundWindow(existing);
		}
		if (hMutex)
			CloseHandle(hMutex);
		return 0;
	}

	Gdiplus::GdiplusStartupInput gpIn;
	ULONG_PTR gpToken = 0;
	Gdiplus::GdiplusStartup(&gpToken, &gpIn, nullptr);

	INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
	InitCommonControlsEx(&icc);

	g_app.hInst = hInst;
	g_app.pcName = SunshineApi::getComputerNameUtf8();
	g_app.gpu = SunshineApi::detectHardware();
	g_app.settings = SunshineApi::loadSettings();
	g_app.bridge->preferredLanIp = g_app.settings.preferredLanIp;
	g_app.lanIp = SunshineApi::resolveSelectedLanIp(g_app.settings.preferredLanIp, &g_app.gpu.primaryIsWifi,
							&g_app.lanAdapterName);
	SunshineApi::loadCredentials(g_app.bridge->creds);

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = MainWndProc;
	wc.hInstance = hInst;
	wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
	wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(1));
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = nullptr;
	wc.lpszClassName = L"MoonlightOBSSenderWnd";
	RegisterClassExW(&wc);

	DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
	HWND hwnd = CreateWindowExW(0, wc.lpszClassName, trW(StrId::WindowTitle).c_str(), style, CW_USEDEFAULT,
				    CW_USEDEFAULT, 640, 640, nullptr, nullptr, hInst, nullptr);
	if (!hwnd) {
		Gdiplus::GdiplusShutdown(gpToken);
		if (hMutex)
			CloseHandle(hMutex);
		return 1;
	}

	ShowWindow(hwnd, nCmdShow);
	UpdateWindow(hwnd);

	MSG msg = {};
	while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
		if (!IsDialogMessageW(hwnd, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	Gdiplus::GdiplusShutdown(gpToken);
	if (hMutex)
		CloseHandle(hMutex);
	return static_cast<int>(msg.wParam);
}
