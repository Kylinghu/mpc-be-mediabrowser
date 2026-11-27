/*
 * (C) 2026 see Authors.txt
 *
 * This file is part of MPC-BE.
 *
 * MPC-BE is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MPC-BE is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "stdafx.h"
#include "MainFrm.h"
#include "MediaBrowserWnd.h"

#include <ExtLib/ui/coolsb/coolscroll.h>

// CMediaBrowserWnd

CMediaBrowserWnd::CMediaBrowserWnd(CMainFrame* pMainFrame)
	: m_pMainFrame(pMainFrame)
{
}

CMediaBrowserWnd::~CMediaBrowserWnd()
{
}

IMPLEMENT_DYNAMIC(CMediaBrowserWnd, CWnd)

BEGIN_MESSAGE_MAP(CMediaBrowserWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_WM_TIMER()
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEMOVE()
	ON_WM_MOUSELEAVE()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_CAPTURECHANGED()
	ON_WM_SETCURSOR()
	ON_WM_MOUSEACTIVATE()
	ON_WM_SIZE()
	ON_WM_MOUSEWHEEL()
END_MESSAGE_MAP()

BOOL CMediaBrowserWnd::PreCreateWindow(CREATESTRUCT& cs)
{
	if (!CWnd::PreCreateWindow(cs)) {
		return FALSE;
	}

	cs.style &= ~WS_BORDER;
	cs.dwExStyle &= ~WS_EX_CLIENTEDGE;

	return TRUE;
}

BOOL CMediaBrowserWnd::Create(CWnd* pOwnerWnd)
{
	if (::IsWindow(m_hWnd)) {
		return TRUE;
	}

	// Owned WS_POPUP without WS_EX_TOPMOST / WS_EX_LAYERED / WS_EX_NOACTIVATE:
	// the owned-window mechanism alone keeps the drawer above its owner and
	// follows the owner's topmost state.
	return CreateEx(WS_EX_TOOLWINDOW, AfxRegisterWndClass(0), nullptr,
		WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
		RECT{ 0, 0, 0, 0 }, pOwnerWnd, 0, nullptr);
}

int CMediaBrowserWnd::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	if (CWnd::OnCreate(lpCreateStruct) == -1) {
		return -1;
	}

	ScaleFonts();

	VERIFY(m_tree.Create(
		WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN
		| TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
		CRect(0, 0, 0, 0), this, 1));
	m_tree.SetFont(&m_font);

	// Step 1 placeholder tree: real control on purpose, to expose child focus,
	// wheel and WM_MOUSELEAVE problems early.
	const CAppSettings& s = AfxGetAppSettings();
	m_savedWidthDIP = std::clamp(s.iMediaBrowserWidthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);

	{
		CString strFolder;
		HTREEITEM hSeason1 = m_tree.InsertItem(L"剧集 / 第一季");
		HTREEITEM hSeason2 = m_tree.InsertItem(L"剧集 / 第二季");
		HTREEITEM hMovies = m_tree.InsertItem(L"剧场版");
		m_tree.InsertItem(L"特别篇");

		for (unsigned i = 1; i <= 24; i++) {
			strFolder.Format(L"第一季 第%02u话 一个故意超长的标题名称用于尽早暴露横向滚动条与文本省略问题 [1080p][HEVC][AAC].mkv", i);
			m_tree.InsertItem(strFolder, hSeason1);
		}
		for (unsigned i = 1; i <= 12; i++) {
			strFolder.Format(L"第二季 第%02u话 测试条目 [1080p].mkv", i);
			m_tree.InsertItem(strFolder, hSeason2);
		}
		m_tree.InsertItem(L"剧场版 01 时间轴的彼端 [2160p][HDR].mkv", hMovies);
		m_tree.InsertItem(L"剧场版 02 群青的终章 [2160p][HDR].mkv", hMovies);
		m_tree.InsertItem(L"剧场版 03 世界的答案 [2160p][HDR].mkv", hMovies);
	}

	ApplyTheme();
	if (s.bUseDarkTheme) {
		InitializeCoolSB(m_tree.m_hWnd, ThemeRGB);
	}

	return 0;
}

void CMediaBrowserWnd::OnDestroy()
{
	DisarmTimers();
	CWnd::OnDestroy();
}

void CMediaBrowserWnd::ScaleFonts()
{
	NONCLIENTMETRICSW ncm = { sizeof(NONCLIENTMETRICSW) };
	VERIFY(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, ncm.cbSize, &ncm, 0));
	ncm.lfMessageFont.lfHeight = m_pMainFrame->ScaleSystemToMonitorY(ncm.lfMessageFont.lfHeight);

	m_font.DeleteObject();
	VERIFY(m_font.CreateFontIndirectW(&ncm.lfMessageFont));
	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetFont(&m_font);
	}
}

// theme

void CMediaBrowserWnd::ApplyTheme()
{
	const CAppSettings& s = AfxGetAppSettings();
	if (::IsWindow(m_tree.m_hWnd)) {
		if (s.bUseDarkTheme) {
			m_tree.SetBkColor(ThemeRGB(10, 15, 20));
			m_tree.SetTextColor(ThemeRGB(165, 170, 175));
			m_tree.SetLineColor(ThemeRGB(45, 50, 55));
		} else {
			m_tree.SetBkColor(::GetSysColor(COLOR_WINDOW));
			m_tree.SetTextColor(::GetSysColor(COLOR_WINDOWTEXT));
			m_tree.SetLineColor(::GetSysColor(COLOR_BTNFACE));
		}
		m_tree.Invalidate();
	}
	if (::IsWindow(m_hWnd)) {
		Invalidate();
	}
}

// layout

int CMediaBrowserWnd::CalcDisplayWidth() const
{
	// Unified clamp: never wider than 600 DIP or 60% of the view, and on very
	// small windows shrink below the 220 DIP floor instead of overflowing.
	const int upper = std::min(m_pMainFrame->ScaleX(MAX_WIDTH_DIP), (m_anchorRect.Width() * 60) / 100);
	if (upper < m_pMainFrame->ScaleX(MIN_WIDTH_DIP)) {
		return upper;
	}
	return std::min(m_pMainFrame->ScaleX(m_savedWidthDIP), upper);
}

void CMediaBrowserWnd::CalcTopBarRects()
{
	CRect rcClient;
	GetClientRect(&rcClient);

	const int headerH = m_pMainFrame->ScaleY(HEADER_DIP);
	const int btn = m_pMainFrame->ScaleY(20);
	const int margin = m_pMainFrame->ScaleX(8);

	r_Close = CRect(rcClient.right - margin - btn, (headerH - btn) / 2, rcClient.right - margin, (headerH + btn) / 2);
	r_Pin = CRect(r_Close.left - margin - btn, r_Close.top, r_Close.left - margin, r_Close.bottom);
}

void CMediaBrowserWnd::LayoutChildren()
{
	CRect rcClient;
	GetClientRect(&rcClient);

	const int headerH = m_pMainFrame->ScaleY(HEADER_DIP);
	m_tree.MoveWindow(0, headerH, rcClient.Width(), std::max(0, rcClient.Height() - headerH));
}

void CMediaBrowserWnd::UpdatePosition()
{
	if (!m_pMainFrame) {
		return;
	}

	m_anchorRect = m_pMainFrame->GetVideoViewRect();
	if (m_anchorRect.IsRectEmpty()) {
		return;
	}

	const int width = CalcDisplayWidth();
	MoveWindow(m_anchorRect.right - width, m_anchorRect.top, width, m_anchorRect.Height());
}

// state machine

bool CMediaBrowserWnd::IsInTriggerBand(const CPoint& ptScreen) const
{
	if (m_anchorRect.IsRectEmpty()) {
		return false;
	}
	const CRect band(m_anchorRect.right - m_pMainFrame->ScaleX(TRIGGER_DIP), m_anchorRect.top, m_anchorRect.right, m_anchorRect.bottom);
	return band.PtInRect(ptScreen) ? true : false;
}

bool CMediaBrowserWnd::IsCursorOverDrawer() const
{
	CPoint pt;
	if (!GetCursorPos(&pt)) {
		return false;
	}
	CRect rc;
	GetWindowRect(&rc);
	return rc.PtInRect(pt) ? true : false;
}

bool CMediaBrowserWnd::IsMouseCapturedInDrawer() const
{
	const CWnd* pCapture = GetCapture();
	return pCapture && (pCapture->GetSafeHwnd() == GetSafeHwnd() || ::IsChild(GetSafeHwnd(), pCapture->GetSafeHwnd()));
}

bool CMediaBrowserWnd::IsAutoHideFrozen() const
{
	return m_bPinned || m_bInteractionLocked || IsMouseCapturedInDrawer();
}

void CMediaBrowserWnd::StartOneShotTimer(const UINT_PTR timerId, const DWORD delayMs)
{
	// KillTimer does not flush a WM_TIMER already queued, so every timer carries
	// a deadline that OnTimer validates before acting.
	m_timerDeadline = GetTickCount64() + delayMs;
	SetTimer(timerId, delayMs, nullptr);
}

bool CMediaBrowserWnd::TimerExpired(const UINT_PTR /*timerId*/) const
{
	return GetTickCount64() >= m_timerDeadline;
}

void CMediaBrowserWnd::DisarmTimers()
{
	if (::IsWindow(m_hWnd)) {
		KillTimer(TIMER_SHOW);
		KillTimer(TIMER_HIDE);
	}
	m_timerDeadline = 0;
}

void CMediaBrowserWnd::RequestShow()
{
	if (!m_pMainFrame->CanShowMediaBrowser()) {
		return;
	}

	if (m_state == MBS_VISIBLE) {
		UpdatePosition();
		return;
	}

	m_state = MBS_PENDING_SHOW;
	StartOneShotTimer(TIMER_SHOW, SHOW_DELAY_MS);
}

void CMediaBrowserWnd::RequestHide()
{
	if (IsAutoHideFrozen()) {
		return;
	}

	m_state = MBS_PENDING_HIDE;
	StartOneShotTimer(TIMER_HIDE, HIDE_DELAY_MS);
}

void CMediaBrowserWnd::HideDrawer(bool bSuppressAutoShow/* = false*/)
{
	DisarmTimers();

	const bool bHadFocus = ::IsWindow(m_hWnd)
		&& (::GetFocus() == GetSafeHwnd() || ::IsChild(GetSafeHwnd(), ::GetFocus()));

	if (::IsWindow(m_hWnd) && IsWindowVisible()) {
		ShowWindow(SW_HIDE);
	}
	m_state = MBS_HIDDEN;

	if (bHadFocus && m_pMainFrame->GetSafeHwnd()) {
		// Return keyboard focus so space/arrows control playback again.
		m_pMainFrame->SetFocus();
	}

	if (bSuppressAutoShow) {
		m_bSuppressAutoShowUntilLeave = true;
	}
}

void CMediaBrowserWnd::ForceHide()
{
	// Pinned / locked or not: application lost focus, got minimized, entered an
	// exclusive fullscreen mode, the feature was disabled or the app is closing.
	DisarmTimers();
	m_bDraggingWidth = false;
	m_bInteractionLocked = false;
	HideDrawer(false);
}

void CMediaBrowserWnd::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent == TIMER_SHOW) {
		if (m_state != MBS_PENDING_SHOW || !TimerExpired(nIDEvent)) {
			return;
		}
		KillTimer(TIMER_SHOW);
		m_timerDeadline = 0;

		CPoint pt;
		m_anchorRect = m_pMainFrame->GetVideoViewRect();
		if (!GetCursorPos(&pt) || !m_pMainFrame->CanShowMediaBrowser() || !IsInTriggerBand(pt)) {
			m_state = MBS_HIDDEN;
			return;
		}

		UpdatePosition();
		ShowWindow(SW_SHOWNOACTIVATE);
		m_state = MBS_VISIBLE;
		m_bOpenedByShortcut = false;
		return;
	}

	if (nIDEvent == TIMER_HIDE) {
		if (m_state != MBS_PENDING_HIDE || !TimerExpired(nIDEvent)) {
			return;
		}
		KillTimer(TIMER_HIDE);
		m_timerDeadline = 0;

		if (IsAutoHideFrozen()) {
			m_state = MBS_VISIBLE;
			return;
		}

		CPoint pt;
		if (!GetCursorPos(&pt)) {
			HideDrawer();
			return;
		}
		CRect rc;
		GetWindowRect(&rc);
		if (rc.PtInRect(pt) || IsInTriggerBand(pt)) {
			// Cursor came back (e.g. moved into a child control): stay visible.
			m_state = MBS_VISIBLE;
			return;
		}

		HideDrawer();
		return;
	}

	CWnd::OnTimer(nIDEvent);
}

// host integration

void CMediaBrowserWnd::OnHostMouseMove(const CPoint& ptScreen)
{
	if (!::IsWindow(m_hWnd)) {
		return;
	}

	m_anchorRect = m_pMainFrame->GetVideoViewRect();

	if (!m_pMainFrame->CanShowMediaBrowser()) {
		if (IsDrawerVisible() || m_state == MBS_PENDING_SHOW) {
			ForceHide();
		}
		return;
	}

	const bool inBand = IsInTriggerBand(ptScreen);
	const bool overDrawer = IsCursorOverDrawer();

	if (m_bSuppressAutoShowUntilLeave) {
		if (!inBand && !overDrawer) {
			m_bSuppressAutoShowUntilLeave = false;
		}
		if (!IsDrawerVisible()) {
			return;
		}
	}

	switch (m_state) {
		case MBS_HIDDEN:
			if (inBand) {
				RequestShow();
			}
			break;

		case MBS_PENDING_SHOW:
			if (!inBand) {
				// Left the band before the 150 ms confirmation: drop the request.
				KillTimer(TIMER_SHOW);
				m_timerDeadline = 0;
				m_state = MBS_HIDDEN;
			}
			break;

		case MBS_VISIBLE:
			if (m_bOpenedByShortcut) {
				break; // stays open until the mouse actually enters the drawer
			}
			if (m_state == MBS_VISIBLE && m_bInteractionLocked) {
				break; // width drag in progress, the cursor may leave freely
			}
			if (overDrawer || inBand) {
				if (IsAutoHideFrozen() || m_state == MBS_PENDING_HIDE) {
					KillTimer(TIMER_HIDE);
					m_timerDeadline = 0;
					m_state = MBS_VISIBLE;
				}
			} else {
				RequestHide();
			}
			break;

		case MBS_PENDING_HIDE:
			if (overDrawer || inBand || IsAutoHideFrozen()) {
				KillTimer(TIMER_HIDE);
				m_timerDeadline = 0;
				m_state = MBS_VISIBLE;
			}
			break;
	}
}

void CMediaBrowserWnd::OnHostClick()
{
	// A click on the host while the drawer was opened by shortcut ends the grace period.
	m_bOpenedByShortcut = false;
}

void CMediaBrowserWnd::ShowByShortcut()
{
	if (!m_pMainFrame->CanShowMediaBrowser()) {
		return;
	}

	DisarmTimers();
	m_bSuppressAutoShowUntilLeave = false;
	UpdatePosition();
	if (!IsWindowVisible()) {
		ShowWindow(SW_SHOWNOACTIVATE);
	}
	m_state = MBS_VISIBLE;
	m_bOpenedByShortcut = true;
}

void CMediaBrowserWnd::CloseByUser()
{
	m_bOpenedByShortcut = false;
	HideDrawer(true);
}

void CMediaBrowserWnd::ToggleByUser()
{
	if (IsDrawerVisible()) {
		CloseByUser();
	} else {
		ShowByShortcut();
	}
}

void CMediaBrowserWnd::OnViewRectChanged()
{
	if (::IsWindow(m_hWnd) && IsDrawerVisible()) {
		UpdatePosition();
		LayoutChildren();
	}
}

void CMediaBrowserWnd::OnSettingsChanged()
{
	const CAppSettings& s = AfxGetAppSettings();
	m_savedWidthDIP = std::clamp(s.iMediaBrowserWidthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);
	ScaleFonts();
	ApplyTheme();
	if (::IsWindow(m_hWnd) && IsDrawerVisible()) {
		UpdatePosition();
		LayoutChildren();
	}
}

bool CMediaBrowserWnd::HandleExternalMouseWheel(const short zDelta)
{
	// The wheel reached the frame while the cursor hovers the drawer: scroll the
	// tree here and consume the message, never bouncing it back to the host.
	if (!IsDrawerVisible() || !::IsWindow(m_tree.m_hWnd)) {
		return false;
	}

	CPoint pt;
	if (!GetCursorPos(&pt)) {
		return false;
	}
	CRect rc;
	GetWindowRect(&rc);
	if (!rc.PtInRect(pt)) {
		return false;
	}

	m_tree.SendMessageW(WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(static_cast<short>(zDelta))), MAKELPARAM(pt.x, pt.y));
	return true;
}

// keyboard

BOOL CMediaBrowserWnd::PreTranslateMessage(MSG* pMsg)
{
	if (pMsg->message == WM_KEYDOWN && pMsg->wParam == VK_ESCAPE && IsDrawerVisible()) {
		// Esc only closes the drawer, never exits fullscreen; swallow the key.
		CloseByUser();
		return TRUE;
	}

	return CWnd::PreTranslateMessage(pMsg);
}

// interaction

int CMediaBrowserWnd::OnMouseActivate(CWnd* pDesktopWnd, UINT nHitTest, UINT message)
{
	UNREFERENCED_PARAMETER(pDesktopWnd);
	UNREFERENCED_PARAMETER(nHitTest);
	UNREFERENCED_PARAMETER(message);

	// Clicking the drawer gives it focus (buttons, tree keyboard control).
	return MA_ACTIVATE;
}

BOOL CMediaBrowserWnd::OnSetCursor(CWnd* pWnd, UINT nHitTest, UINT message)
{
	if (nHitTest == HTCLIENT) {
		CPoint pt;
		if (GetCursorPos(&pt)) {
			ScreenToClient(&pt);
			if (pt.x <= m_pMainFrame->ScaleX(HANDLE_DIP)) {
				SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
				return TRUE;
			}
		}
	}

	return CWnd::OnSetCursor(pWnd, nHitTest, message);
}

void CMediaBrowserWnd::OnLButtonDown(UINT nFlags, CPoint point)
{
	if (r_Close.PtInRect(point)) {
		CloseByUser();
		return;
	}
	if (r_Pin.PtInRect(point)) {
		m_bPinned = !m_bPinned;
		Invalidate();
		return;
	}

	if (point.x <= m_pMainFrame->ScaleX(HANDLE_DIP)) {
		// Client-area width drag: the right edge stays anchored to the view.
		m_bDraggingWidth = true;
		m_bInteractionLocked = true;
		SetCapture();
		return;
	}

	CWnd::OnLButtonDown(nFlags, point);
}

void CMediaBrowserWnd::OnMouseMove(UINT nFlags, CPoint point)
{
	if (!m_bTrackingMouseLeave) {
		TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, GetSafeHwnd(), 0 };
		if (TrackMouseEvent(&tme)) {
			m_bTrackingMouseLeave = true;
		}
	}

	if (m_bOpenedByShortcut) {
		// First real mouse entry ends the shortcut-open grace period.
		m_bOpenedByShortcut = false;
	}

	if (m_state == MBS_PENDING_HIDE) {
		KillTimer(TIMER_HIDE);
		m_timerDeadline = 0;
		m_state = MBS_VISIBLE;
	}

	if (m_bDraggingWidth) {
		CPoint pt;
		if (GetCursorPos(&pt)) {
			const int upper = std::min(m_pMainFrame->ScaleX(MAX_WIDTH_DIP), (m_anchorRect.Width() * 60) / 100);
			const int minW = std::min(m_pMainFrame->ScaleX(MIN_WIDTH_DIP), upper);
			const int width = std::clamp(static_cast<int>(m_anchorRect.right - pt.x), minW, upper);
			CRect rc;
			GetWindowRect(&rc);
			SetWindowPos(nullptr, m_anchorRect.right - width, rc.top, width, rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
			LayoutChildren();
		}
		return;
	}

	CWnd::OnMouseMove(nFlags, point);
}

void CMediaBrowserWnd::OnMouseLeave()
{
	m_bTrackingMouseLeave = false;

	if (m_state == MBS_VISIBLE && !IsAutoHideFrozen()) {
		// Not an immediate hide: the 400 ms timer re-checks the cursor, so
		// moving over the tree (a child window) or back in time is safe.
		RequestHide();
	}
}

void CMediaBrowserWnd::OnLButtonUp(UINT nFlags, CPoint point)
{
	if (m_bDraggingWidth) {
		m_bDraggingWidth = false;
		m_bInteractionLocked = false;
		if (GetCapture() == this) {
			ReleaseCapture();
		}

		// Normal end of drag: persist the new width in DIP immediately.
		CRect rc;
		GetWindowRect(&rc);
		const int widthDIP = MulDiv(rc.Width(), 96, std::max(1, m_pMainFrame->GetDPIX()));
		m_savedWidthDIP = std::clamp(widthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);

		CAppSettings& s = AfxGetAppSettings();
		s.iMediaBrowserWidthDIP = m_savedWidthDIP;
		AfxGetProfile().WriteInt(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_WIDTHDIP, m_savedWidthDIP);
		return;
	}

	CWnd::OnLButtonUp(nFlags, point);
}

void CMediaBrowserWnd::OnCaptureChanged(CWnd* pWndLostCapture)
{
	if (m_bDraggingWidth && pWndLostCapture != this) {
		// Capture lost mid-drag (e.g. a dialog appeared): just unlock, no persist.
		m_bDraggingWidth = false;
		m_bInteractionLocked = false;
	}

	CWnd::OnCaptureChanged(pWndLostCapture);
}

BOOL CMediaBrowserWnd::OnMouseWheel(UINT nFlags, short zDelta, CPoint pt)
{
	UNREFERENCED_PARAMETER(nFlags);

	// The drawer (or tree) received the wheel directly: scroll the tree and
	// consume, never forward back to the frame.
	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SendMessageW(WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(static_cast<short>(zDelta))), MAKELPARAM(pt.x, pt.y));
		return TRUE;
	}

	return CWnd::OnMouseWheel(nFlags, zDelta, pt);
}

void CMediaBrowserWnd::OnSize(UINT nType, int cx, int cy)
{
	CWnd::OnSize(nType, cx, cy);

	if (::IsWindow(m_tree.m_hWnd)) {
		CalcTopBarRects();
		LayoutChildren();
	}
}

// painting

BOOL CMediaBrowserWnd::OnEraseBkgnd(CDC* pDC)
{
	const CAppSettings& s = AfxGetAppSettings();

	CRect rc;
	GetClientRect(&rc);
	const COLORREF color = s.bUseDarkTheme ? ThemeRGB(10, 15, 20) : ::GetSysColor(COLOR_WINDOW);
	pDC->FillSolidRect(rc, color);

	return TRUE;
}

void CMediaBrowserWnd::OnPaint()
{
	CPaintDC dc(this);
	const CAppSettings& s = AfxGetAppSettings();

	CRect rcClient;
	GetClientRect(&rcClient);
	const int headerH = m_pMainFrame->ScaleY(HEADER_DIP);
	CRect rcHeader(0, 0, rcClient.Width(), headerH);

	if (s.bUseDarkTheme) {
		dc.FillSolidRect(rcHeader, ThemeRGB(45, 50, 55));
		dc.FillSolidRect(CRect(rcHeader.left, rcHeader.bottom, rcClient.right, rcHeader.bottom + 1), ThemeRGB(0, 0, 0));
	} else {
		dc.FillSolidRect(rcHeader, ::GetSysColor(COLOR_BTNFACE));
		dc.DrawEdge(rcHeader, EDGE_ETCHED, BF_BOTTOM);
	}

	CRect rcTitle = rcHeader;
	rcTitle.DeflateRect(m_pMainFrame->ScaleX(10), 0, r_Pin.Width() + m_pMainFrame->ScaleX(24), 0);
	CFont* pOldFont = dc.SelectObject(&m_font);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(s.bUseDarkTheme ? ThemeRGB(200, 205, 210) : ::GetSysColor(COLOR_WINDOWTEXT));
	dc.DrawText(ResStr(IDS_MEDIABROWSER_TITLE), rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	dc.SelectObject(pOldFont);

	// Pin (thumbtack, vertical when pinned) and close (x) glyphs.
	CPen penNormal(PS_SOLID, m_pMainFrame->ScaleY(2), s.bUseDarkTheme ? ThemeRGB(165, 170, 175) : ::GetSysColor(COLOR_WINDOWTEXT));
	CPen* pOldPen = dc.SelectObject(&penNormal);

	{
		// close: two crossing lines
		const int inset = m_pMainFrame->ScaleY(6);
		dc.MoveTo(r_Close.left + inset, r_Close.top + inset);
		dc.LineTo(r_Close.right - inset, r_Close.bottom - inset);
		dc.MoveTo(r_Close.right - inset, r_Close.top + inset);
		dc.LineTo(r_Close.left + inset, r_Close.bottom - inset);
	}

	{
		// pin: head + stem, rotated 45 deg when pinned
		CRect rc = r_Pin;
		const int inset = m_pMainFrame->ScaleY(5);
		rc.DeflateRect(inset, inset);
		const CPoint center((rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2);
		const int head = m_pMainFrame->ScaleY(4);

		if (m_bPinned) {
			dc.MoveTo(rc.left, rc.bottom);
			dc.LineTo(rc.right, rc.top);
			dc.MoveTo(center.x - head, center.y + head / 2);
			dc.LineTo(center.x + head, center.y - head / 2);
		} else {
			dc.MoveTo(center.x, rc.top);
			dc.LineTo(center.x, rc.bottom);
			dc.Ellipse(center.x - head, rc.top, center.x + head, rc.top + head * 2);
		}
	}

	dc.SelectObject(pOldPen);
}
