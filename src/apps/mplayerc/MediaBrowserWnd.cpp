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
#include "MediaBrowserText.h"
#include "Misc.h"
#include <cmath>
#include "MediaBrowserWnd.h"
#include "MediaBrowserLayout.h"
#include <initializer_list>
#include "MediaBrowserPath.h"
#include "MediaBrowserFileOps.h"

#include <commctrl.h>
#include <Shlwapi.h>
#include <shellapi.h>

// CMediaBrowserWnd

//#define MEDIABROWSER_TRACE 1
#ifdef MEDIABROWSER_TRACE
static void MbTrace(const wchar_t* fmt, ...)
{
	static bool enabled = [] { wchar_t b[8]; return GetEnvironmentVariableW(L"MEDIABROWSER_TRACE", b, 8) > 0; }();
	if (!enabled) return;
	wchar_t buf[512];
	va_list args;
	va_start(args, fmt);
	_vsnwprintf_s(buf, _TRUNCATE, fmt, args);
	va_end(args);
	FILE* f = nullptr;
	if (_wfopen_s(&f, L"MEDIABROWSER_TRACE.log", L"a, ccs=UTF-8") == 0 && f) {
		fwprintf(f, L"%llu %s\n", (unsigned long long)GetTickCount64(), buf);
		fclose(f);
	}
}
#else
#define MbTrace(...) ((void)0)
#endif

CMediaBrowserWnd::CMediaBrowserWnd(CMainFrame* pMainFrame)
	: m_host(MakeMediaBrowserHost(pMainFrame))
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
	ON_WM_CTLCOLOR()
	ON_WM_DRAWITEM()
	ON_WM_MEASUREITEM()
	ON_EN_CHANGE(2, OnSearchChange)
	ON_LBN_DBLCLK(3, OnSearchPlay)
	ON_NOTIFY(NM_CUSTOMDRAW, 1, OnTreeCustomDraw)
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
	ON_WM_DROPFILES()
	ON_NOTIFY(TVN_ITEMEXPANDING, 1, OnTreeItemExpanding)
	ON_NOTIFY(TVN_ITEMEXPANDED, 1, OnTreeItemExpanded)
	ON_NOTIFY(NM_DBLCLK, 1, OnTreeDblclk)
	ON_NOTIFY(TVN_DELETEITEM, 1, OnTreeDelete)
	ON_NOTIFY(TVN_GETINFOTIP, 1, OnTreeInfoTip)
	ON_NOTIFY(TVN_BEGINLABELEDIT, 1, OnTreeBeginLabelEdit)
	ON_NOTIFY(TVN_ENDLABELEDIT, 1, OnTreeEndLabelEdit)
	ON_MESSAGE(WM_SCAN_READY, OnScanReady)
	ON_MESSAGE(WM_RENAME_READY, OnRenameReady)
	ON_MESSAGE(WM_FILE_READY, OnFileReady)
	ON_MESSAGE(WM_WATCH_READY, OnWatchReady)
	ON_WM_CONTEXTMENU()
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

	ResetInteraction();
	m_windowSession = std::make_shared<int>(0);
	m_bPinned = AfxGetAppSettings().bMediaBrowserPinned;
	ScaleFonts();

	if (!m_tree.Create(
		WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN
		| TVS_FULLROWSELECT | TVS_NOHSCROLL | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_EDITLABELS | TVS_INFOTIP,
		CRect(0, 0, 0, 0), this, 1)) {
		return -1;
	}
	DragAcceptFiles(TRUE);
	m_tree.SetFont(&m_font);
	m_tree.SetItemHeight(m_host->ScaleY(38));
	m_tree.SetIndent(m_host->ScaleX(18));
	TreeView_SetExtendedStyle(m_tree.m_hWnd, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
	if (!m_search.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, CRect(0,0,0,0), this, 2)
			|| !m_searchResults.Create(WS_CHILD | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
				CRect(0,0,0,0), this, 3)) return -1;
	m_search.SetFont(&m_font);
	m_searchResults.SetFont(&m_font);
	m_searchResults.SetItemHeight(0, m_host->ScaleY(54));
	if (m_tips.Create(this, TTS_ALWAYSTIP | TTS_NOPREFIX)) {
		const UINT labels[] = { IDS_MB_ADD_ROOT, IDS_MB_REFRESH_ALL, IDS_MB_PIN, IDS_AG_CLOSE, IDS_MB_LOCATE, IDS_MB_SORT, IDS_CLEAR };
		CRect empty(0, 0, 0, 0);
		for (UINT i = 0; i < _countof(labels); ++i) m_tips.AddTool(this, BrowserText(labels[i]), &empty, i + 1);
		m_tips.Activate(TRUE);
	}
	m_search.SendMessageW(EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(static_cast<LPCWSTR>(BrowserText(IDS_MB_FILTER))));
	m_searchDirty = false;
	m_filterActive = false;
	m_searchIds.clear();

	const CAppSettings& s = AfxGetAppSettings();
	m_savedWidthDIP = std::clamp(s.iMediaBrowserWidthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);
	m_model.Start(m_hWnd, WM_SCAN_READY);
	m_fileWorker.Start(m_hWnd, WM_FILE_READY);
	m_watch.Start(m_hWnd, WM_WATCH_READY);
	LoadBrowseState();
	m_firstOpen = true;
	m_openSession = false;
	m_currentPath.Empty();
	if (m_host->IsMediaLoaded()) m_currentPath = MediaBrowserPath::Normalize(m_host->GetCurrentMediaPath());
	m_locatePending = AfxGetAppSettings().bMediaBrowserFollowPlayback && !m_currentPath.IsEmpty();
	m_highlightDirty = true;
	PopulateTree();

	ApplyTheme();
	

	return 0;
}

void CMediaBrowserWnd::OnDestroy()
{
	SaveBrowseState();
	m_watch.Stop();
	m_watchDirty.clear();
	KillTimer(TIMER_WATCH_REFRESH);
	m_historyPositions.clear();
	m_historyTick = 0;
	CancelRestore();
	m_windowSession.reset();
	m_fileOperationActive = false;
	m_closeAfterFileOperation = false;
	m_fileWorker.Stop();
	m_fileChange.reset();
	KillTimer(TIMER_FILE_RESULT);
	KillTimer(TIMER_FILTER);
	m_searchIds.clear();
	m_searchDirty = false;
	m_filterActive = false;
	if (::IsWindow(m_search.m_hWnd)) RemoveWindowSubclass(m_search.m_hWnd, TreeSubclassProc, 1);
	if (::IsWindow(m_searchResults.m_hWnd)) RemoveWindowSubclass(m_searchResults.m_hWnd, TreeSubclassProc, 1);
	if (::IsWindow(m_tips.m_hWnd)) m_tips.DestroyWindow();
	m_hotTreeItem = nullptr;
	m_hotResult = -1;
	StopTreeUpdate();
	m_model.Stop();
	m_scanResults.clear();
	m_apply.reset();
	m_playIntent.reset();
	m_nodes.clear();
	m_nodeItems.clear();
	m_highlighted.clear();
	m_locateRetried.clear();
	m_hint = nullptr;
	m_renameNode = 0;
	m_renameName.Empty();
	m_selectAfterRefresh.Empty();
	m_labelEditing = false;
	m_menuActive = false;
	StopMotion();
	DisarmTimers();
	if (::IsWindow(m_tree.m_hWnd)) {
		RemoveWindowSubclass(m_tree.m_hWnd, TreeSubclassProc, 1);
	}
	ResetInteraction();
	CWnd::OnDestroy();
}

void CMediaBrowserWnd::ScaleFonts()
{
	NONCLIENTMETRICSW metrics = { sizeof(NONCLIENTMETRICSW) };
	VERIFY(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, metrics.cbSize, &metrics, 0));
	auto face = metrics.lfMessageFont;
	const int body = std::max(14, std::abs(static_cast<int>(face.lfHeight)));
	const int text = std::max(m_host->ScaleY(14), m_host->ScaleSystemToMonitorY(body));
	auto* fallback = CFont::FromHandle(reinterpret_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT)));
	for (CWnd* child : std::initializer_list<CWnd*>{ &m_tree, &m_search, &m_searchResults }) {
		if (::IsWindow(child->m_hWnd)) child->SetFont(fallback, FALSE);
	}
	auto font = [&](CFont& target, int height, int weight) {
		target.DeleteObject();
		face.lfHeight = -height;
		face.lfWeight = weight;
		VERIFY(target.CreateFontIndirectW(&face));
	};
	font(m_font, text, FW_NORMAL);
	font(m_strongFont, text, FW_SEMIBOLD);
	font(m_titleFont, text + m_host->ScaleY(3), FW_SEMIBOLD);
	font(m_metaFont, std::max(m_host->ScaleY(12), text - m_host->ScaleY(2)), FW_NORMAL);
	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetFont(&m_font);
		m_tree.SetIndent(m_host->ScaleX(18));
		m_tree.SetItemHeight(m_host->ScaleY(38));
	}
	if (::IsWindow(m_search.m_hWnd)) m_search.SetFont(&m_font);
	if (::IsWindow(m_searchResults.m_hWnd)) {
		m_searchResults.SetFont(&m_font);
		m_searchResults.SetItemHeight(0, m_host->ScaleY(54));
	}
}

void CMediaBrowserWnd::ApplyTheme()
{
	const auto& s = AfxGetAppSettings();
	HIGHCONTRASTW hc{ sizeof(hc) };
	if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
		const COLORREF bg = ::GetSysColor(COLOR_WINDOW), fg = ::GetSysColor(COLOR_WINDOWTEXT);
		m_colors = { bg, fg, fg, fg, bg, bg, bg, fg, bg };
	} else if (s.bUseDarkTheme) {
		m_colors = { ThemeRGB(22, 26, 32), ThemeRGB(232, 236, 242), ThemeRGB(163, 174, 188),
			ThemeRGB(54, 61, 71), ThemeRGB(33, 39, 47), ThemeRGB(37, 44, 53), ThemeRGB(49, 59, 71),
			ThemeRGB(106, 211, 201), ThemeRGB(26, 63, 64) };
	} else {
		m_colors = { RGB(250, 251, 252), RGB(27, 37, 47), RGB(83, 99, 116),
			RGB(219, 225, 230), RGB(239, 242, 246), RGB(234, 239, 243), RGB(221, 229, 238),
			RGB(0, 105, 98), RGB(215, 241, 236) };
	}
	m_searchBrush.DeleteObject();
	m_bodyBrush.DeleteObject();
	m_searchBrush.CreateSolidBrush(m_colors.field);
	m_bodyBrush.CreateSolidBrush(m_colors.background);
	// Keep native scroll, keyboard and accessibility behaviour. Only the
	// presentation is replaced; there is no second tree or Shell icon probe.
	for (CWnd* child : std::initializer_list<CWnd*>{ &m_tree, &m_search, &m_searchResults }) {
		if (::IsWindow(child->m_hWnd))
			VERIFY(SetWindowSubclass(child->m_hWnd, TreeSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this)));
	}
	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetBkColor(m_colors.background);
		m_tree.SetTextColor(m_colors.foreground);
	}
	if (::IsWindow(m_hWnd)) RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// layout

int CMediaBrowserWnd::CalcDisplayWidth() const
{
	// Unified clamp: never wider than 600 DIP or 60% of the view, and on very
	// small windows shrink below the 220 DIP floor instead of overflowing.
	const int upper = std::min(m_host->ScaleX(MAX_WIDTH_DIP), (m_anchorRect.Width() * 60) / 100);
	if (upper < m_host->ScaleX(MIN_WIDTH_DIP)) {
		return upper;
	}
	return std::min(m_host->ScaleX(m_savedWidthDIP), upper);
}

void CMediaBrowserWnd::CalcTopBarRects()
{
	CRect client;
	GetClientRect(&client);
	const auto p = MediaBrowserLayout::Calculate(client.Width(), client.Height(), m_host->GetDPIX(), m_filterActive);
	auto rect = [](const MediaBrowserLayout::Box& b) { return CRect(b.x0, b.y0, b.x1, b.y1); };
	r_Title = rect(p.title);
	r_Add = rect(p.add);
	r_Locate = rect(p.locate);
	r_Refresh = rect(p.refresh);
	r_Pin = rect(p.pin);
	r_Close = rect(p.close);
	r_Field = rect(p.field);
	r_Edit = rect(p.edit);
	r_Clear = rect(p.clear);
	r_Sort = rect(p.sort);
	r_Body = rect(p.body);
	if (::IsWindow(m_tips.m_hWnd)) {
		CRect* tools[] = { &r_Add, &r_Refresh, &r_Pin, &r_Close, &r_Locate, &r_Sort, &r_Clear };
		for (UINT i = 0; i < _countof(tools); ++i) m_tips.SetToolRect(this, i + 1, tools[i]);
	}
}

void CMediaBrowserWnd::LayoutChildren()
{
	if (::IsWindow(m_search.m_hWnd)) m_search.MoveWindow(r_Edit, TRUE);
	CRect body(r_Body);
	body.OffsetRect(m_bodyOffset, 0);
	if (::IsWindow(m_searchResults.m_hWnd)) m_searchResults.MoveWindow(body, TRUE);
	if (::IsWindow(m_tree.m_hWnd)) m_tree.MoveWindow(body, TRUE);
	Invalidate(FALSE);
}

void CMediaBrowserWnd::ShowSortMenu()
{
	CMenu menu;
	if (!menu.CreatePopupMenu()) return;
	const auto mode = AfxGetAppSettings().iMediaBrowserSort;
	const UINT strings[] = { IDS_MB_SORT_NAME, IDS_MB_SORT_MODIFIED, IDS_MB_SORT_SIZE };
	for (UINT i = 0; i < _countof(strings); ++i)
		menu.AppendMenuW(MF_STRING, i + 1, BrowserText(strings[i]));
	menu.CheckMenuRadioItem(1, 3, mode + 1, MF_BYCOMMAND);
	CPoint where(r_Sort.right, r_Sort.bottom);
	ClientToScreen(&where);
	const std::weak_ptr<int> session = m_windowSession;
	m_menuActive = true;
	const UINT selected = menu.TrackPopupMenu(TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, where.x, where.y, this);
	if (session.expired()) return;
	m_menuActive = false;
	if (selected >= 1 && selected <= 3) SetSortMode(selected - 1);
	ScheduleTreeUpdate();
	RecheckAutoHide();
}

CRect CMediaBrowserWnd::OpenRect() const
{
	return CRect(m_anchorRect.right - CalcDisplayWidth(), m_anchorRect.top,
		m_anchorRect.right, m_anchorRect.bottom);
}

bool CMediaBrowserWnd::PointerInOpenRect() const
{
	CPoint pt;
	return GetCursorPos(&pt) && OpenRect().PtInRect(pt);
}

void CMediaBrowserWnd::UpdatePosition()
{
	if (!m_host || !::IsWindow(m_hWnd)) return;
	const CRect anchor = m_host->GetVideoViewRect();
	if (anchor.IsRectEmpty()) return;
	if (m_motionActive && anchor == m_anchorRect && OpenRect() == m_motionRect) {
		return; // repeated host layout messages must not restart motion
	}
	m_anchorRect = anchor;
	if (m_motionActive) {
		// Settle on real resize/DPI changes, rather than relayout every frame.
		FinishMotion();
		if (!IsDrawerVisible()) return;
	}
	const CRect target = OpenRect();
	CRect current;
	GetWindowRect(&current);
	if (current != target) {
		SetWindowPos(nullptr, target.left, target.top, target.Width(), target.Height(),
			SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

void CMediaBrowserWnd::StopMotion()
{
	if (::IsWindow(m_hWnd)) KillTimer(TIMER_MOTION);
	m_motionActive = false;
}

bool CMediaBrowserWnd::ApplyMotionFrame()
{
	// The popup, its hit area and its header stay at their final coordinates.
	// Windows clips the moving child to its parent. Never move or reshape the
	// top-level window on a motion tick.
	if (r_Body.IsRectEmpty()) return false;
	const double phase = std::clamp(m_motion.position, 0.0, 1.0);
	const int offset = static_cast<int>((1.0 - phase) * r_Body.Width() + 0.5);
	if (offset == m_bodyOffset) return true;
	CWnd* body = m_filterActive ? static_cast<CWnd*>(&m_searchResults) : static_cast<CWnd*>(&m_tree);
	if (!body->SetWindowPos(nullptr, r_Body.left + offset, r_Body.top, 0, 0,
			SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)) return false;
	m_bodyOffset = offset;
	return true;
}

void CMediaBrowserWnd::FinishMotion()
{
	const bool opening = m_motionOpening;
	StopMotion();
	if (!opening) {
		HideDrawer(m_manualClosing);
		return;
	}
	m_motion.Reset(1.0);
	if (m_state != MBS_PENDING_HIDE) m_state = MBS_VISIBLE;
	const CRect target = OpenRect();
	CRect current;
	GetWindowRect(&current);
	if (current != target) {
		SetWindowPos(nullptr, target.left, target.top, target.Width(), target.Height(),
			SWP_NOZORDER | SWP_NOACTIVATE);
	}
	if (m_bodyOffset) {
		m_bodyOffset = 0;
		LayoutChildren();
	}
	if (!IsWindowVisible()) ShowWindow(SW_SHOWNOACTIVATE);
	TrackCurrentPointer();
	OnDrawerOpened();
	RecheckAutoHide();
}

void CMediaBrowserWnd::StartMotion(bool opening)
{
	if (!::IsWindow(m_hWnd)) return;
	if (m_motionActive && m_motionOpening == opening) return;
	if (opening && !m_motionActive && IsDrawerVisible()) {
		DisarmTimers();
		m_state = MBS_VISIBLE;
		return;
	}
	if (opening && !m_host->CanShowMediaBrowser()) return;

	if (m_motionActive) {
		// Reverse at the last presented phase, without jumping to an endpoint.
		StopMotion();
	} else if (opening) {
		UpdatePosition(); // full-size layout once, while hidden
		m_motionRect = OpenRect();
		m_motion.Reset(IsDrawerVisible() ? 1.0 : 0.0);
	} else {
		m_motionRect = OpenRect();
		m_motion.Reset(1.0);
	}
	DisarmTimers();
	m_motionOpening = opening;
	m_motionActive = true;
	m_state = opening ? MBS_VISIBLE : MBS_CLOSING;

	BOOL animate = TRUE;
	::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
	if (!animate || !AfxGetAppSettings().bMediaBrowserAnimate || !ApplyMotionFrame()) {
		FinishMotion();
		return;
	}
	if (opening) {
		if (!IsWindowVisible()) ShowWindow(SW_SHOWNOACTIVATE);
		BeginBrowseSession(); // overlap the first async scan with the slide
	}
	m_motionTime = std::chrono::steady_clock::now();
	if (!SetTimer(TIMER_MOTION, MOTION_TICK_MS, nullptr)) FinishMotion();
}

void CMediaBrowserWnd::TickMotion()
{
	if (!m_motionActive) return;
	if (!m_host->CanShowMediaBrowser()) {
		ForceHide();
		return;
	}
	if (!m_motionOpening && !m_manualClosing && (IsCursorOverDrawer() || IsAutoHideFrozen())) {
		StartMotion(true);
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	const double elapsed = std::chrono::duration<double>(now - m_motionTime).count();
	m_motionTime = now;
	if (m_motion.Advance(m_motionOpening, elapsed)) {
		FinishMotion();
		return;
	}
	if (!ApplyMotionFrame()) FinishMotion();
}

// state machine

static MediaBrowserLayout::Box ViewBox(const CRect& r)
{
	return { static_cast<int>(r.left), static_cast<int>(r.top), static_cast<int>(r.right), static_cast<int>(r.bottom) };
}

DWORD CMediaBrowserWnd::RevealDelayAt(const CPoint& ptScreen, bool allowExit) const
{
	return MediaBrowserLayout::RevealDelayMs(ViewBox(m_anchorRect), ptScreen.x, ptScreen.y, m_host->GetDPIX(), allowExit);
}

static bool IsPointerBusy()
{
	return ::GetCapture() || ((::GetKeyState(VK_LBUTTON) | ::GetKeyState(VK_RBUTTON) |
		::GetKeyState(VK_MBUTTON)) & 0x8000);
}

bool CMediaBrowserWnd::IsCursorOverDrawer() const
{
	if (!IsDrawerVisible()) {
		return false;
	}
	CPoint pt;
	if (!GetCursorPos(&pt)) {
		return false;
	}
	CRect rc;
	GetWindowRect(&rc);
	CRect visible;
	visible.IntersectRect(&rc, &m_anchorRect);
	return visible.PtInRect(pt) ? true : false;
}

bool CMediaBrowserWnd::IsMouseCapturedInDrawer() const
{
	const CWnd* pCapture = GetCapture();
	return pCapture && (pCapture->GetSafeHwnd() == GetSafeHwnd() || ::IsChild(GetSafeHwnd(), pCapture->GetSafeHwnd()));
}

bool CMediaBrowserWnd::IsAutoHideFrozen() const
{
	return m_bPinned || m_bInteractionLocked || m_menuActive || m_labelEditing || m_fileOperationActive || IsMouseCapturedInDrawer();
}

void CMediaBrowserWnd::StartOneShotTimer(const UINT_PTR timerId, const DWORD delayMs)
{
	// KillTimer does not flush a WM_TIMER already queued, so every timer carries
	// a deadline that OnTimer validates before acting.
	m_timerDeadline = GetTickCount64() + delayMs;
	const UINT_PTR ok = SetTimer(timerId, delayMs, nullptr);
	MbTrace(L"StartOneShotTimer id=%u delay=%u ret=%u", (unsigned)timerId, (unsigned)delayMs, (unsigned)ok);
	if (!ok) {
		m_timerDeadline = 0;
		if (timerId == TIMER_SHOW) m_state = MBS_HIDDEN;
		else if (timerId == TIMER_HIDE) m_state = MBS_VISIBLE;
	}
}

bool CMediaBrowserWnd::ConsumeOneShotTimer(UINT_PTR timerId)
{
	const ULONGLONG now = GetTickCount64();
	if (now < m_timerDeadline) {
		// WM_TIMER may be early, or left over from a previous request.
		// Waiting for the next periodic tick adds another full hover delay.
		StartOneShotTimer(timerId, static_cast<DWORD>(m_timerDeadline - now));
		return false;
	}
	KillTimer(timerId);
	m_timerDeadline = 0;
	return true;
}

void CMediaBrowserWnd::DisarmTimers()
{
	MbTrace(L"DisarmTimers");
	if (::IsWindow(m_hWnd)) {
		KillTimer(TIMER_SHOW);
		KillTimer(TIMER_HIDE);
	}
	m_timerDeadline = 0;
}

void CMediaBrowserWnd::RequestShow(DWORD delayMs)
{
	if (!AfxGetAppSettings().bMediaBrowserHover || m_fileOperationActive) return;
	if (!m_host->CanShowMediaBrowser() || IsPointerBusy()) return;
	m_state = MBS_PENDING_SHOW;
	m_hoverSince = GetTickCount64();
	StartOneShotTimer(TIMER_SHOW, delayMs);
}

void CMediaBrowserWnd::RequestHide()
{
	if (m_state != MBS_VISIBLE || IsAutoHideFrozen()) {
		MbTrace(L"RequestHide rejected (state=%d frozen=%d)", (int)m_state, (int)IsAutoHideFrozen());
		return;
	}
	MbTrace(L"RequestHide -> pending");

	CPoint cursor;
	const DWORD delay = GetCursorPos(&cursor)
		? MediaBrowserLayout::ExitDelayMs(ViewBox(m_anchorRect), OpenRect().left, cursor.x, cursor.y, m_host->GetDPIX())
		: MediaBrowserLayout::HideDelayMs;
	m_state = MBS_PENDING_HIDE;
	StartOneShotTimer(TIMER_HIDE, delay);
}

void CMediaBrowserWnd::HideDrawer(bool bSuppressAutoShow, bool restoreFocus)
{
	MbTrace(L"HideDrawer suppress=%d restoreFocus=%d state=%d", (int)bSuppressAutoShow, (int)restoreFocus, (int)m_state);
	KillTimer(TIMER_FILTER);
	KillTimer(TIMER_WATCH_REFRESH);
	m_watch.SetDirectories({});
	for (const auto id : m_watchDirty) {
		const auto it = m_nodes.find(ItemById(id));
		if (it != m_nodes.end()) it->second.lastScan = 0;
	}
	m_watchDirty.clear();
	StopTreeUpdate();
	m_openSession = false;
	StopMotion();
	DisarmTimers();
	if (bSuppressAutoShow) {
		// Record the cursor at the final hide as well as at the close request:
		// the pointer may have moved during the closing transition.
		m_bSuppressAutoShowUntilLeave = true;
		GetCursorPos(&m_closePointer);
	}

	const bool bHadFocus = ::IsWindow(m_hWnd)
		&& (::GetFocus() == GetSafeHwnd() || ::IsChild(GetSafeHwnd(), ::GetFocus()));

	m_state = MBS_HIDDEN;
	m_motion.Reset(0.0);
	m_manualClosing = false;
	m_bOpenedByShortcut = false;
	m_bDraggingWidth = false;
	m_bInteractionLocked = false;
	if (::IsWindow(m_hWnd)) {
		if (IsMouseCapturedInDrawer()) {
			::ReleaseCapture();
		}
		if (IsWindowVisible()) ShowWindow(SW_HIDE);
		if (m_bodyOffset) {
			m_bodyOffset = 0;
			LayoutChildren();
		}
	}

	const HWND foreground = ::GetForegroundWindow();
	if (restoreFocus && bHadFocus && m_host->GetSafeHwnd() && foreground
			&& ::GetAncestor(foreground, GA_ROOTOWNER) == m_host->GetSafeHwnd()) {
		// Return keyboard focus so space/arrows control playback again.
		m_host->SetFocus();
	}
}

void CMediaBrowserWnd::ForceHide()
{
	// Pinned / locked or not: application lost focus, got minimized, entered an
	// exclusive fullscreen mode, the feature was disabled or the app is closing.
	HideDrawer(false, false);
}

void CMediaBrowserWnd::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent == TIMER_FILE_RESULT) { FinishFileChange(); return; }
	if (nIDEvent == TIMER_WATCH_REFRESH) { ApplyWatchChanges(); return; }
	if (nIDEvent == TIMER_FILTER) { ApplyFilter(); return; }
	if (nIDEvent == TIMER_TREE_UPDATE) {
		ApplyTreeBatch();
		return;
	}
	if (nIDEvent == TIMER_MOTION) {
		TickMotion();
		return;
	}
	if (nIDEvent == TIMER_SHOW) {
		if (m_state != MBS_PENDING_SHOW || !ConsumeOneShotTimer(nIDEvent)) return;

		CPoint pt;
		m_anchorRect = m_host->GetVideoViewRect();
		const DWORD delayMs = GetCursorPos(&pt) ? RevealDelayAt(pt, true) : 0;
		if (!delayMs || !AfxGetAppSettings().bMediaBrowserHover || !m_host->CanShowMediaBrowser() ||
				m_fileOperationActive || IsPointerBusy()) {
			m_state = MBS_HIDDEN;
			return;
		}
		// Entering the window from outside crosses the fast edge first.
		// Honour the longer dwell if the pointer has moved further in.
		const auto elapsed = GetTickCount64() - m_hoverSince;
		if (elapsed < delayMs) {
			StartOneShotTimer(TIMER_SHOW, delayMs - static_cast<DWORD>(elapsed));
			return;
		}

		m_bOpenedByShortcut = false;
		StartMotion(true);
		return;
	}

	if (nIDEvent == TIMER_HIDE) {
		if (m_state != MBS_PENDING_HIDE || !ConsumeOneShotTimer(nIDEvent)) return;

		if (IsAutoHideFrozen()) {
			m_state = MBS_VISIBLE;
			return;
		}

		CPoint pt;
		if (!GetCursorPos(&pt)) {
			HideDrawer();
			return;
		}
		if (IsCursorOverDrawer() || (m_motionActive && m_motionOpening && PointerInOpenRect()) || RevealDelayAt(pt)) {
			// Cursor came back (e.g. moved into a child control): stay visible.
			m_state = MBS_VISIBLE;
			TrackCurrentPointer();
			return;
		}

		// The same small overshoot that was allowed to open the drawer must
		// not immediately close it. Outside the view there may be no more
		// mouse messages, so recheck only while the cursor is in this strip.
		if (!IsPointerBusy() && m_host->CanShowMediaBrowser() && RevealDelayAt(pt, true)) {
			StartOneShotTimer(TIMER_HIDE, MediaBrowserLayout::HideDelayMs);
			return;
		}
		StartMotion(false);
		return;
	}

	CWnd::OnTimer(nIDEvent);
}

// host integration

void CMediaBrowserWnd::OnHostMouseMove(const CPoint& ptScreen)
{
	UNREFERENCED_PARAMETER(ptScreen);
	if (!::IsWindow(m_hWnd)) {
		return;
	}

	// Use the real cursor: forwarded host messages can be stale when the
	// moving popup changes which window is underneath it.
	CPoint cursor;
	if (!GetCursorPos(&cursor)) return;
	if (!m_motionActive) m_anchorRect = m_host->GetVideoViewRect();

	if (!m_host->CanShowMediaBrowser()) {
		MbTrace(L"hostmove: cannot show (state=%d)", (int)m_state);
		if (IsDrawerVisible() || m_state == MBS_PENDING_SHOW) {
			ForceHide();
		}
		return;
	}
	const DWORD delayMs = RevealDelayAt(cursor, m_state == MBS_PENDING_SHOW);
	const bool inBand = delayMs != 0;
	MbTrace(L"hostmove: state=%d inBand=%d overDrawer=%d suppress=%d shortcut=%d locked=%d",
		(int)m_state, (int)inBand, (int)IsCursorOverDrawer(),
		(int)m_bSuppressAutoShowUntilLeave, (int)m_bOpenedByShortcut, (int)m_bInteractionLocked);

	const bool overDrawer = IsCursorOverDrawer() || (m_motionActive && m_motionOpening && PointerInOpenRect());

	if (m_bSuppressAutoShowUntilLeave) {
		if (m_manualClosing || cursor == m_closePointer
				|| (inBand && RevealDelayAt(m_closePointer))) {
			return;
		}
		// If the drawer closed with the cursor already outside the band,
		// a genuine move directly into it is a new entry, not a phantom move.
		m_bSuppressAutoShowUntilLeave = false;
	}

	switch (m_state) {
		case MBS_HIDDEN:
			if (inBand) {
				RequestShow(delayMs);
			}
			break;

		case MBS_PENDING_SHOW:
			if (!inBand || IsPointerBusy()) {
				DisarmTimers();
				m_state = MBS_HIDDEN;
			} else if (GetTickCount64() + delayMs < m_timerDeadline) {
				// Reach the fast edge without waiting for the longer dwell.
				StartOneShotTimer(TIMER_SHOW, delayMs);
			}
			break;

		case MBS_VISIBLE:
			if (m_bOpenedByShortcut) {
				break; // stays open until the mouse actually enters the drawer
			}
			if (m_bInteractionLocked) {
				break; // width drag in progress, the cursor may leave freely
			}
			if (!overDrawer && !inBand) {
				RequestHide();
			}
			break;

		case MBS_CLOSING:
			if (!m_manualClosing && (overDrawer || inBand || IsAutoHideFrozen())) StartMotion(true);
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

void CMediaBrowserWnd::OnHostMouseLeave(const CPoint& lastInView)
{
	// A fast swipe can skip the entire band between WM_MOUSEMOVE samples.
	// Use the view's last real sample, not stale posted frame messages.
	if (!::IsWindow(m_hWnd) || m_bSuppressAutoShowUntilLeave) return;
	if (m_state == MBS_PENDING_SHOW) {
		// A move from the dwell band straight past the edge can skip the
		// last in-view mouse message. Re-evaluate the existing deadline.
		OnHostMouseMove(lastInView);
		return;
	}
	if (m_state != MBS_HIDDEN) return;
	m_anchorRect = m_host->GetVideoViewRect();
	if (!m_anchorRect.PtInRect(lastInView) || m_anchorRect.right - lastInView.x > m_host->ScaleX(96)) return;
	CPoint cursor;
	if (!GetCursorPos(&cursor) || cursor.x < m_anchorRect.right) return;
	if (const DWORD delay = RevealDelayAt(cursor, true)) RequestShow(delay);
}

void CMediaBrowserWnd::OnHostClick()
{
	if (m_state == MBS_PENDING_SHOW) {
		DisarmTimers();
		m_state = MBS_HIDDEN;
	}
	// A click on the host while the drawer was opened by shortcut ends the grace period.
	if (m_bOpenedByShortcut) {
		m_bOpenedByShortcut = false;
		RecheckAutoHide();
	}
}

void CMediaBrowserWnd::ShowByShortcut()
{
	if (!::IsWindow(m_hWnd) || !m_host->CanShowMediaBrowser()) return;
	m_manualClosing = false;
	m_bSuppressAutoShowUntilLeave = false;
	if (!m_motionActive) m_anchorRect = m_host->GetVideoViewRect();
	m_bOpenedByShortcut = !PointerInOpenRect();
	StartMotion(true);
}

void CMediaBrowserWnd::CloseByUser()
{
	if (m_manualClosing) return;
	m_bOpenedByShortcut = false;
	m_bSuppressAutoShowUntilLeave = true;
	GetCursorPos(&m_closePointer);
	if (m_bDraggingWidth || IsMouseCapturedInDrawer()) {
		HideDrawer(true);
		return;
	}
	m_manualClosing = true;
	StartMotion(false);
}

void CMediaBrowserWnd::ToggleByUser()
{
	if (m_state == MBS_CLOSING || !IsDrawerVisible()) ShowByShortcut();
	else CloseByUser();
}

void CMediaBrowserWnd::OnViewRectChanged()
{
	if (::IsWindow(m_hWnd) && IsDrawerVisible()) {
		UpdatePosition();
	}
}

void CMediaBrowserWnd::OnSettingsChanged()
{
	if (!::IsWindow(m_hWnd)) {
		return;
	}
	const CAppSettings& s = AfxGetAppSettings();
	m_savedWidthDIP = std::clamp(s.iMediaBrowserWidthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);
	ScaleFonts();
	ApplyTheme();
	if (::IsWindow(m_hWnd) && IsDrawerVisible()) {
		UpdatePosition();
		if (IsDrawerVisible()) {
			CalcTopBarRects();
			LayoutChildren();
		}
	}
}

bool CMediaBrowserWnd::HandleExternalMouseWheel(UINT nFlags, short zDelta, CPoint point)
{
	if (!IsDrawerVisible() || !IsCursorOverDrawer()) {
		return false;
	}
	GetCursorPos(&point);
	ScrollTree(nFlags, zDelta, point);
	return true;
}

void CMediaBrowserWnd::ScrollTree(UINT nFlags, short delta, CPoint pt)
{
	MbTrace(L"ScrollTree flags=%d delta=%d", (int)nFlags, (int)delta);
	if (!m_bRoutingWheel && ::IsWindow(m_tree.m_hWnd)) {
		m_bRoutingWheel = true;
		CWnd* target = m_filterActive ? static_cast<CWnd*>(&m_searchResults) : static_cast<CWnd*>(&m_tree);
		target->SendMessageW(WM_MOUSEWHEEL, MAKEWPARAM(nFlags, static_cast<WORD>(delta)), MAKELPARAM(pt.x, pt.y));
		m_bRoutingWheel = false;
	}
}

void CMediaBrowserWnd::TrackPointer(HWND hwnd, bool nonClient)
{
	TRACKMOUSEEVENT tme = { sizeof(tme), static_cast<DWORD>(TME_LEAVE | (nonClient ? TME_NONCLIENT : 0)), hwnd, 0 };
	::TrackMouseEvent(&tme);
}

void CMediaBrowserWnd::TrackCurrentPointer()
{
	if (!IsDrawerVisible() || !IsCursorOverDrawer()) {
		return;
	}
	CPoint pt;
	if (!GetCursorPos(&pt)) {
		return;
	}
	const HWND hwnd = ::WindowFromPoint(pt);
	if (hwnd == m_tree.m_hWnd || hwnd == m_search.m_hWnd || hwnd == m_searchResults.m_hWnd) {
		const LRESULT hit = ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y));
		TrackPointer(hwnd, hit != HTCLIENT);
	} else if (hwnd == m_hWnd) {
		TrackPointer(hwnd);
	}
}

void CMediaBrowserWnd::OnPointerEntered(const wchar_t* reason)
{
	MbTrace(L"OnPointerEntered via %s (state=%d)", reason, (int)m_state);
	if (m_manualClosing) return;
	m_bOpenedByShortcut = false;
	if (m_state == MBS_CLOSING) StartMotion(true);
	if (m_state == MBS_PENDING_HIDE) {
		DisarmTimers();
		m_state = MBS_VISIBLE;
	}
}

void CMediaBrowserWnd::RecheckAutoHide()
{
	if (m_state == MBS_HIDDEN || m_manualClosing || !IsDrawerVisible()) {
		return;
	}
	const bool over = IsCursorOverDrawer() || (m_motionActive && m_motionOpening && PointerInOpenRect());
	MbTrace(L"RecheckAutoHide: over=%d shortcut=%d frozen=%d state=%d", (int)over, (int)m_bOpenedByShortcut, (int)IsAutoHideFrozen(), (int)m_state);
	if (over) {
		// Never rearm TrackMouseEvent from a leave notification. A modal
		// menu or dialog can own the mouse even when the cursor is over this
		// row. Rearming here would immediately post another WM_MOUSELEAVE
		// and starve input and timers. Real mouse moves restart tracking.
		OnPointerEntered(L"RecheckAutoHide");
	} else if (!m_bOpenedByShortcut && !IsAutoHideFrozen()) {
		RequestHide();
	}
}

LRESULT CALLBACK CMediaBrowserWnd::TreeSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
	auto* drawer = reinterpret_cast<CMediaBrowserWnd*>(data);
	if (msg == WM_NCDESTROY) {
		RemoveWindowSubclass(hwnd, TreeSubclassProc, id);
		return DefSubclassProc(hwnd, msg, wp, lp);
	}
	if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_KEYDOWN) {
		drawer->m_locatePending = false;
		drawer->m_followSuspended = true;
		drawer->CancelRestore();
	}
	const bool tree = hwnd == drawer->m_tree.m_hWnd;
	const bool results = hwnd == drawer->m_searchResults.m_hWnd;
	if (tree || results) {
		auto* source = tree ? static_cast<CWnd*>(&drawer->m_tree) : static_cast<CWnd*>(&drawer->m_searchResults);
		// Do not enter the tree's native right-drag loop or let it deliver a
		// second popup. Keep both client and screen coordinates signed.
		if (msg == WM_RBUTTONUP) return 0;
		if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK || msg == WM_CONTEXTMENU) {
			CPoint point(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
			if (msg != WM_CONTEXTMENU) {
				::SetFocus(hwnd);
				::ClientToScreen(hwnd, &point);
			}
			drawer->OnContextMenu(source, point);
			return 0;
		}
		if (msg == WM_MOUSEMOVE) {
			const CPoint point(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
			drawer->UpdateRowHover(hwnd, &point);
		} else if (msg == WM_MOUSELEAVE || msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN) {
			drawer->UpdateRowHover(hwnd, nullptr);
		}
		if (tree && msg == WM_LBUTTONDOWN && drawer->m_hint && !drawer->m_fileOperationActive) {
			const CPoint point(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
			if (drawer->m_tree.HitTest(point) == drawer->m_hint) {
				drawer->BrowseForRoot();
				return 0;
			}
		}
	}
	if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
		drawer->Invalidate(FALSE);
		if (tree || results) ::InvalidateRect(hwnd, nullptr, FALSE);
	}
	if (msg == WM_MOUSEMOVE || msg == WM_NCMOUSEMOVE) {
		drawer->TrackPointer(hwnd, msg == WM_NCMOUSEMOVE);
		MbTrace(L"tree move: over=%d", (int)drawer->IsCursorOverDrawer());
		if (drawer->IsCursorOverDrawer()) {
			drawer->OnPointerEntered(L"tree-move");
		} else {
			drawer->RecheckAutoHide();
		}
	}
	if (msg == WM_MOUSEWHEEL) {
		// Consume the wheel so nothing propagates to the host volume logic;
		// the native tree proc performs the scrolling itself.
		const bool wasRouting = drawer->m_bRoutingWheel;
		drawer->m_bRoutingWheel = true;
		const LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
		drawer->m_bRoutingWheel = wasRouting;
		drawer->UpdateWatch();
		MbTrace(L"tree wheel: delta=%d -> %d", (short)HIWORD(wp), (int)result);
		return 0;
	}
	const LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
	if (msg == WM_VSCROLL) drawer->UpdateWatch();
	if (msg == WM_MOUSELEAVE || msg == WM_NCMOUSELEAVE || msg == WM_CAPTURECHANGED
			|| msg == WM_LBUTTONUP || msg == WM_NCLBUTTONUP) {
		drawer->RecheckAutoHide();
	}
	return result;
}

// keyboard

BOOL CMediaBrowserWnd::HandleBrowserKey(MSG* pMsg)
{
	if (m_labelEditing || m_fileOperationActive) return FALSE;
	if ((pMsg->message == WM_KEYDOWN || (pMsg->message == WM_SYSKEYDOWN && pMsg->wParam == VK_F10)) && IsDrawerVisible()) {
		const bool tree = pMsg->hwnd == m_tree.m_hWnd;
		const bool results = pMsg->hwnd == m_searchResults.m_hWnd;
		const bool search = IsSearchInputWindow(pMsg->hwnd);
		if ((tree || results) && (pMsg->wParam == VK_APPS ||
				(pMsg->wParam == VK_F10 && (::GetKeyState(VK_SHIFT) & 0x8000)))) {
			if (!(pMsg->lParam & (1L << 30))) {
				OnContextMenu(tree ? static_cast<CWnd*>(&m_tree) : static_cast<CWnd*>(&m_searchResults), CPoint(-1, -1));
			}
			return TRUE;
		}
		if (results && pMsg->wParam == VK_DELETE) {
			const int index = m_searchResults.GetCurSel();
			if (!m_searchDirty && index >= 0 && static_cast<size_t>(index) < m_searchIds.size()) {
				const auto item = ItemById(m_searchIds[index]);
				if (item) DeleteVideo(item, false);
			}
			return TRUE;
		}
		if (search && pMsg->wParam == VK_DOWN) {
			if (m_filterActive) {
				if (m_searchDirty) ApplyFilter();
				if (!m_searchIds.empty()) {
					m_searchResults.SetFocus();
					if (m_searchResults.GetCurSel() < 0) m_searchResults.SetCurSel(0);
				}
			} else m_tree.SetFocus();
			return TRUE;
		}
		if (results && pMsg->wParam == VK_UP && m_searchResults.GetCurSel() <= 0) {
			m_search.SetFocus();
			return TRUE;
		}
		// The main frame maps arrows to volume/seek and PageUp/Down to
		// transport. Deliver plain navigation to the focused native list
		// before frame accelerators see it; preserve modified shortcuts.
		if ((tree || results) && pMsg->message == WM_KEYDOWN &&
				!(::GetKeyState(VK_CONTROL) & 0x8000) && !(::GetKeyState(VK_SHIFT) & 0x8000)) {
			switch (pMsg->wParam) {
				case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT:
				case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
					::SendMessageW(pMsg->hwnd, WM_KEYDOWN, pMsg->wParam, pMsg->lParam);
					return TRUE;
			}
		}
		if (tree && pMsg->wParam == VK_RETURN && m_hint && m_tree.GetSelectedItem() == m_hint) {
			BrowseForRoot();
			return TRUE;
		}
		if (pMsg->wParam == VK_RETURN && (IsSearchInputWindow(pMsg->hwnd) || pMsg->hwnd == m_searchResults.m_hWnd)) {
			OnSearchPlay();
			return TRUE;
		}
		if (pMsg->wParam == VK_ESCAPE && m_filterActive && (IsSearchInputWindow(pMsg->hwnd) || pMsg->hwnd == m_searchResults.m_hWnd)) {
			m_search.SetWindowTextW(L"");
			m_tree.SetFocus();
			return TRUE;
		}
		if (pMsg->wParam == 'F' && (::GetKeyState(VK_CONTROL) & 0x8000)
				&& !(::GetKeyState(VK_SHIFT) & 0x8000) && !(::GetKeyState(VK_MENU) & 0x8000)) {
			m_search.SetFocus();
			m_search.SetSel(0, -1);
			return TRUE;
		}
		if (pMsg->wParam == VK_F5) {
			RefreshTree();
			return TRUE;
		}
		if (pMsg->hwnd == m_tree.m_hWnd && (pMsg->wParam == VK_F2 || pMsg->wParam == VK_DELETE)) {
			const auto item = m_tree.GetSelectedItem();
			const auto it = m_nodes.find(item);
			if (it != m_nodes.end()) {
				if (pMsg->wParam == VK_F2 && (it->second.kind == NodeKind::Root || it->second.kind == NodeKind::Video)) m_tree.EditLabel(item);
				else if (pMsg->wParam == VK_DELETE && it->second.kind == NodeKind::Video) DeleteVideo(item, false);
			}
			return TRUE;
		}
		if (pMsg->wParam == VK_RETURN && (pMsg->hwnd == m_tree.m_hWnd)) {
			const auto item = m_tree.GetSelectedItem();
			const auto it = m_nodes.find(item);
			if (it != m_nodes.end() && it->second.kind == NodeKind::Video) {
				PlayNode(item, AfxGetAppSettings().bMediaBrowserPlaySiblings ? PlayMode::Siblings : PlayMode::Single);
				return TRUE;
			}
		}
	}
	if (pMsg->message == WM_KEYDOWN && pMsg->wParam == VK_ESCAPE && IsDrawerVisible()) {
		// Esc only closes the drawer, never exits fullscreen; swallow the key.
		CloseByUser();
		return TRUE;
	}

	return FALSE;
}

BOOL CMediaBrowserWnd::PreTranslateMessage(MSG* pMsg)
{
	if (::IsWindow(m_tips.m_hWnd) && pMsg->message >= WM_MOUSEFIRST && pMsg->message <= WM_MOUSELAST) m_tips.RelayEvent(pMsg);
	if (HandleBrowserKey(pMsg)) return TRUE;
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
			if (HitTool(pt)) {
				SetCursor(LoadCursorW(nullptr, IDC_HAND));
				return TRUE;
			}
			if (pt.x <= m_host->ScaleX(HANDLE_DIP)) {
				SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
				return TRUE;
			}
		}
	}

	return CWnd::OnSetCursor(pWnd, nHitTest, message);
}

void CMediaBrowserWnd::OnLButtonDown(UINT nFlags, CPoint point)
{
	if (m_manualClosing) return;
	if (r_Close.PtInRect(point)) {
		CloseByUser();
		return;
	}
	if (m_fileOperationActive) return;
	if (r_Clear.PtInRect(point)) {
		m_search.SetWindowTextW(L"");
		m_search.SetFocus();
		return;
	}
	if (r_Field.PtInRect(point)) { m_search.SetFocus(); return; }
	if (r_Sort.PtInRect(point)) { ShowSortMenu(); return; }
	if (r_Add.PtInRect(point)) {
		if (m_filterActive) m_search.SetWindowTextW(L"");
		BrowseForRoot();
		return;
	}
	if (r_Refresh.PtInRect(point)) { RefreshTree(true); return; }
	if (r_Locate.PtInRect(point)) { LocateCurrent(); return; }
	if (r_Pin.PtInRect(point)) {
		m_bPinned = !m_bPinned;
		AfxGetAppSettings().bMediaBrowserPinned = m_bPinned;
		AfxGetProfile().WriteBool(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_PINNED, m_bPinned);
		Invalidate();
		RecheckAutoHide();
		return;
	}

	if (point.x <= m_host->ScaleX(HANDLE_DIP) && !m_motionActive) {
		// Client-area width drag: the right edge stays anchored to the view.
		m_bDraggingWidth = true;
		m_bInteractionLocked = true;
		OnPointerEntered(L"drag-start");
		SetCapture();
		return;
	}

	CWnd::OnLButtonDown(nFlags, point);
}

void CMediaBrowserWnd::OnMouseMove(UINT nFlags, CPoint point)
{
	UpdateButtonHover(m_bDraggingWidth ? CPoint(-1, -1) : point);
	TrackPointer(m_hWnd);
	if (IsCursorOverDrawer()) {
		OnPointerEntered(L"drawer-move");
	}

	if (m_bDraggingWidth) {
		CPoint pt;
		if (GetCursorPos(&pt)) {
			const int upper = std::min(m_host->ScaleX(MAX_WIDTH_DIP), (m_anchorRect.Width() * 60) / 100);
			const int minW = std::min(m_host->ScaleX(MIN_WIDTH_DIP), upper);
			const int width = std::clamp(static_cast<int>(m_anchorRect.right - pt.x), minW, upper);
			CRect rc;
			GetWindowRect(&rc);
			SetWindowPos(nullptr, m_anchorRect.right - width, rc.top, width, rc.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		}
		return;
	}

	CWnd::OnMouseMove(nFlags, point);
}

void CMediaBrowserWnd::OnMouseLeave()
{
	UpdateButtonHover(CPoint(-1, -1));
	RecheckAutoHide();
}

void CMediaBrowserWnd::EndWidthDrag(bool saveWidth)
{
	if (!m_bDraggingWidth) {
		return;
	}
	m_bDraggingWidth = false;
	m_bInteractionLocked = false;
	if (::GetCapture() == m_hWnd) {
		::ReleaseCapture();
	}
	if (saveWidth) {
		CRect rc;
		GetWindowRect(&rc);
		const int widthDIP = MulDiv(rc.Width(), 96, std::max(1, m_host->GetDPIX()));
		if (widthDIP >= MIN_WIDTH_DIP) {
			m_savedWidthDIP = std::clamp(widthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);
			AfxGetAppSettings().iMediaBrowserWidthDIP = m_savedWidthDIP;
			AfxGetProfile().WriteInt(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_WIDTHDIP, m_savedWidthDIP);
		}
	} else if (IsDrawerVisible()) {
		UpdatePosition();
	}
	RecheckAutoHide();
}

void CMediaBrowserWnd::OnLButtonUp(UINT nFlags, CPoint point)
{
	if (m_bDraggingWidth) {
		EndWidthDrag(true);
		return;
	}
	CWnd::OnLButtonUp(nFlags, point);
	RecheckAutoHide();
}

void CMediaBrowserWnd::OnCaptureChanged(CWnd* pWndLostCapture)
{
	if (m_bDraggingWidth && ::GetCapture() != m_hWnd) {
		EndWidthDrag(false);
	}
	CWnd::OnCaptureChanged(pWndLostCapture);
	RecheckAutoHide();
}

BOOL CMediaBrowserWnd::OnMouseWheel(UINT nFlags, short zDelta, CPoint pt)
{
	ScrollTree(nFlags, zDelta, pt);
	return TRUE;
}

void CMediaBrowserWnd::ResetInteraction()
{
	m_state = MBS_HIDDEN;
	m_timerDeadline = 0;
	m_bPinned = false;
	m_hoverButton = 0;
	m_bInteractionLocked = false;
	m_bSuppressAutoShowUntilLeave = false;
	m_bOpenedByShortcut = false;
	m_bRoutingWheel = false;
	m_bDraggingWidth = false;
	m_manualClosing = false;
	m_motionActive = false;
	m_motionOpening = false;
	m_motion.Reset(0.0);
	m_bodyOffset = 0;
	m_closePointer = CPoint(-1, -1);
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

int CMediaBrowserWnd::HitTool(CPoint point) const
{
	const CRect* tools[] = { &r_Add, &r_Refresh, &r_Pin, &r_Close, &r_Locate, &r_Sort, &r_Clear };
	for (int i = 0; i < static_cast<int>(_countof(tools)); ++i) if (tools[i]->PtInRect(point)) return i + 1;
	return 0;
}

void CMediaBrowserWnd::UpdateButtonHover(CPoint point)
{
	const int button = HitTool(point);
	if (button != m_hoverButton) {
		m_hoverButton = button;
		Invalidate(FALSE);
	}
}

void CMediaBrowserWnd::DrawGlyph(CDC& dc, Glyph icon, CPoint center, COLORREF color)
{
	// 18 DIP line icons. No dependency on an installed symbol font.
	const int state = dc.SaveDC();
	CPen stroke(PS_SOLID, std::max(1, m_host->ScaleX(1)), color);
	dc.SelectObject(&stroke);
	dc.SelectStockObject(NULL_BRUSH);
	dc.OffsetViewportOrg(center.x, center.y);
	const auto x = [&](int v) { return (v < 0 ? -1 : 1) * m_host->ScaleX(std::abs(v)); };
	const auto y = [&](int v) { return (v < 0 ? -1 : 1) * m_host->ScaleY(std::abs(v)); };
	auto line = [&](int a, int b, int c, int d) { dc.MoveTo(x(a), y(b)); dc.LineTo(x(c), y(d)); };
	auto circle = [&](int r) { dc.Ellipse(x(-r), y(-r), x(r) + 1, y(r) + 1); };
	switch (icon) {
	case Glyph::Add:
		line(0,-7,0,8); line(-7,0,8,0); break;
	case Glyph::Close:
		line(-5,-5,6,6); line(5,-5,-6,6); break;
	case Glyph::Sort:
		line(-7,-5,1,-5); line(-7,0,-1,0); line(-7,5,-3,5);
		line(5,-6,5,6); line(2,3,5,6); line(5,6,8,3); break;
	case Glyph::Locate:
		circle(6); circle(2);
		line(-9,0,-5,0); line(6,0,10,0); line(0,-9,0,-5); line(0,6,0,10); break;
	case Glyph::Refresh:
		dc.Arc(x(-6),y(-6),x(6)+1,y(6)+1,x(6),y(-3),x(6),y(2));
		line(6,-7,6,-2); line(6,-2,1,-2); break;
	case Glyph::Pin:
		line(-4,-6,5,-6); line(-3,-6,-3,-1); line(3,-6,3,-1);
		line(-3,-1,-6,2); line(3,-1,6,2); line(-6,2,7,2); line(0,2,0,8); break;
	case Glyph::Search:
		dc.Ellipse(x(-7), y(-7), x(4)+1, y(4)+1); line(3,3,8,8); break;
	case Glyph::Video:
		dc.RoundRect(x(-8),y(-6),x(8)+1,y(6)+1,x(5),y(5));
		line(-2,-3,3,0); line(3,0,-2,3); line(-2,3,-2,-3); break;
	case Glyph::Folder:
		line(-8,-6,-2,-6); line(-2,-6,0,-4); line(0,-4,8,-4);
		line(8,-4,8,6); line(8,6,-8,6); line(-8,6,-8,-6); line(-8,-2,8,-2); break;
	case Glyph::Playing:
		for (int i = 0; i < 4; ++i) {
			const int h = i == 1 ? 7 : i == 2 ? 4 : i == 3 ? 6 : 3;
			dc.FillSolidRect(x(-7 + i * 4), y(-h), x(2), y(2 * h), color);
		}
		break;
	case Glyph::Clock:
		circle(6); line(0,-3,0,0); line(0,0,3,2); break;
	case Glyph::Right:
		line(-2,-4,2,0); line(2,0,-2,4); break;
	case Glyph::Down:
		line(-4,-2,0,2); line(0,2,4,-2); break;
	}
	dc.RestoreDC(state);
}

BOOL CMediaBrowserWnd::OnEraseBkgnd(CDC*)
{
	return TRUE;
}

void CMediaBrowserWnd::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(&client);
	const auto& c = m_colors;
	const auto x = [&](int v) { return m_host->ScaleX(v); };
	dc.FillSolidRect(client, c.background);
	dc.FillSolidRect(0, 0, 1, client.Height(), c.divider);
	const int grip = std::min(m_host->ScaleY(38), client.Height());
	dc.FillSolidRect(x(2), (client.Height() - grip) / 2, x(2), grip, c.divider);
	dc.SetBkMode(TRANSPARENT);
	auto box = [&](CRect rc, COLORREF fill, COLORREF border) {
		CBrush brush(fill);
		CPen pen(PS_SOLID, 1, border);
		const int state = dc.SaveDC();
		dc.SelectObject(&brush);
		dc.SelectObject(&pen);
		dc.RoundRect(rc, CPoint(x(12), x(12)));
		dc.RestoreDC(state);
	};
	if (!r_Title.IsRectEmpty()) {
		auto* old = dc.SelectObject(&m_titleFont);
		dc.SetTextColor(c.foreground);
		dc.DrawText(BrowserText(IDS_MEDIABROWSER_TITLE), r_Title, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_SINGLELINE | DT_NOPREFIX);
		dc.SelectObject(old);
	}
	if (!r_Field.IsRectEmpty()) {
		const bool focused = ::GetFocus() == m_search.m_hWnd;
		box(r_Field, c.field, focused ? c.accent : c.divider);
		DrawGlyph(dc, Glyph::Search, CPoint(r_Field.left + x(16), r_Field.CenterPoint().y), focused ? c.accent : c.muted);
	}
	const auto tool = [&](int id, const CRect& rect, Glyph glyph, bool active = false) {
		if (rect.IsRectEmpty()) return;
		const bool hot = m_hoverButton == id;
		if (active || hot) box(rect, active ? c.active : c.hover, active ? c.active : c.hover);
		DrawGlyph(dc, glyph, rect.CenterPoint(), active ? c.accent : hot ? c.foreground : c.muted);
	};
	tool(1, r_Add, Glyph::Add);
	tool(2, r_Refresh, Glyph::Refresh);
	tool(3, r_Pin, Glyph::Pin, m_bPinned);
	tool(4, r_Close, Glyph::Close);
	tool(5, r_Locate, Glyph::Locate);
	tool(6, r_Sort, Glyph::Sort, AfxGetAppSettings().iMediaBrowserSort != 0);
	tool(7, r_Clear, Glyph::Close);
}
