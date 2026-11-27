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

#include <commctrl.h>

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
	ON_NOTIFY(TVN_ITEMEXPANDING, 1, OnTreeItemExpanding)
	ON_NOTIFY(NM_DBLCLK, 1, OnTreeDblclk)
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
	ScaleFonts();

	if (!m_tree.Create(
		WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_CLIPSIBLINGS | WS_CLIPCHILDREN
		| TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
		CRect(0, 0, 0, 0), this, 1)) {
		return -1;
	}
	m_tree.SetFont(&m_font);

	const CAppSettings& s = AfxGetAppSettings();
	m_savedWidthDIP = std::clamp(s.iMediaBrowserWidthDIP, MIN_WIDTH_DIP, MAX_WIDTH_DIP);
	m_rootFolder = s.strMediaBrowserRoot;

	PopulateTree();

	ApplyTheme();
	

	return 0;
}

void CMediaBrowserWnd::OnDestroy()
{
	StopMotion();
	DisarmTimers();
	if (::IsWindow(m_tree.m_hWnd)) {
		RemoveWindowSubclass(m_tree.m_hWnd, TreeSubclassProc, 1);
	}
	ResetInteraction();
	CWnd::OnDestroy();
}

// real directory tree

namespace {
	struct MediaBrowserEntry {
		CStringW name;
		bool folder = false;
	};

	bool MediaBrowserIsMediaFile(const CStringW& name)
	{
		const int dot = name.ReverseFind(L'.');
		if (dot < 0) return false;
		const CStringW ext = CStringW(name).Mid(dot).MakeLower();
		CAppSettings& s = AfxGetAppSettings();
		if (auto mfc = s.m_Formats.FindMediaByExt(ext)) {
			return mfc->GetFileType() != TPlaylist;
		}
		return ext == L".iso";
	}

	void MediaBrowserScanDir(const CStringW& path, std::vector<MediaBrowserEntry>& out)
	{
		WIN32_FIND_DATAW fd = {};
		HANDLE h = FindFirstFileW(path + L"\\*", &fd);
		if (h == INVALID_HANDLE_VALUE) {
			return;
		}
		do {
			if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
				continue;
			}
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				// never descend through junctions/symlinks: expansion would recurse
				if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
					out.push_back({ fd.cFileName, true });
				}
			} else if (MediaBrowserIsMediaFile(fd.cFileName)) {
				out.push_back({ fd.cFileName, false });
			}
		} while (FindNextFileW(h, &fd));
		FindClose(h);
		std::sort(out.begin(), out.end(), [](const MediaBrowserEntry& a, const MediaBrowserEntry& b) {
			if (a.folder != b.folder) {
				return a.folder; // folders first
			}
			const int r = StrCmpLogicalW(a.name, b.name);
			return r ? r < 0 : a.name.CompareNoCase(b.name) < 0;
		});
	}
}

void CMediaBrowserWnd::PopulateTree()
{
	m_itemPaths.clear();
	m_tree.DeleteAllItems();
	m_tree.SelectItem(nullptr);

	if (m_rootFolder.IsEmpty()) {
		m_itemPaths[m_tree.InsertItem(L"右键设置媒体浏览器文件夹...")] = L"";
		return;
	}

	CStringW rootName = m_rootFolder.Mid(m_rootFolder.ReverseFind(L'\\') + 1);
	if (rootName.IsEmpty()) {
		rootName = m_rootFolder;
	}
	const HTREEITEM hRoot = m_tree.InsertItem(rootName);
	m_itemPaths[hRoot] = m_rootFolder;
	m_itemPaths[m_tree.InsertItem(L"", hRoot)] = L""; // expansion placeholder

	m_tree.Expand(hRoot, TVE_EXPAND);
	m_tree.SelectItem(nullptr);
	TreeView_EnsureVisible(m_tree.m_hWnd, hRoot);
}

void CMediaBrowserWnd::PopulateFolderChildren(HTREEITEM hFolder)
{
	const auto it = m_itemPaths.find(hFolder);
	if (it == m_itemPaths.end() || it->second.IsEmpty()) {
		return;
	}

	std::vector<MediaBrowserEntry> entries;
	MediaBrowserScanDir(it->second, entries);
	for (const auto& e : entries) {
		const HTREEITEM hChild = m_tree.InsertItem(e.name, hFolder);
		m_itemPaths[hChild] = it->second + L"\\" + e.name;
		if (e.folder) {
			m_itemPaths[m_tree.InsertItem(L"", hChild)] = L""; // expansion placeholder
		}
	}
}

void CMediaBrowserWnd::OnTreeItemExpanding(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* pNM = reinterpret_cast<NMTREEVIEW*>(pNMHDR);
	*pResult = 0;

	if (!(pNM->action & TVE_EXPAND)) {
		return;
	}

	const auto it = m_itemPaths.find(pNM->itemNew.hItem);
	if (it == m_itemPaths.end() || it->second.IsEmpty()) {
		return;
	}

	// an empty-path child marks a folder whose content was not scanned yet
	const HTREEITEM hDummy = m_tree.GetChildItem(pNM->itemNew.hItem);
	if (hDummy) {
		const auto dummy = m_itemPaths.find(hDummy);
		if (dummy != m_itemPaths.end() && dummy->second.IsEmpty()) {
			m_tree.DeleteItem(hDummy);
			m_itemPaths.erase(dummy);
			PopulateFolderChildren(pNM->itemNew.hItem);
		}
	}
}

void CMediaBrowserWnd::PlayTreeFile(const CStringW& path)
{
	std::list<CString> fns = { CString(path) };
	m_pMainFrame->m_wndPlaylistBar.Append(fns, false);

	auto pOMD = std::unique_ptr<OpenMediaData>(DNew OpenFileData());
	static_cast<OpenFileData*>(pOMD.get())->fi = CStringW(path);
	m_pMainFrame->OpenMedia(std::move(pOMD));
}

void CMediaBrowserWnd::OnTreeDblclk(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* pNM = reinterpret_cast<NMTREEVIEW*>(pNMHDR);
	*pResult = TRUE; // the handlers below fully own double-click behaviour

	const auto it = m_itemPaths.find(pNM->itemNew.hItem);
	if (it == m_itemPaths.end()) {
		return;
	}

	if (it->second.IsEmpty()) {
		if (m_rootFolder.IsEmpty()) {
			BrowseForRoot(); // the hint row
		}
		return;
	}

	const DWORD attr = ::GetFileAttributesW(it->second.GetString());
	if (attr == INVALID_FILE_ATTRIBUTES) {
		return;
	}

	if (attr & FILE_ATTRIBUTE_DIRECTORY) {
		m_tree.Expand(pNM->itemNew.hItem, TVE_TOGGLE);
	} else {
		PlayTreeFile(it->second);
	}
}

void CMediaBrowserWnd::RefreshTree()
{
	PopulateTree();
}

void CMediaBrowserWnd::SetRootFolder(const CStringW& path)
{
	CStringW p = path;
	p.Trim();
	while (p.GetLength() > 3 && (p[p.GetLength() - 1] == L'\\' || p[p.GetLength() - 1] == L'/')) {
		p = p.Left(p.GetLength() - 1); // keep drive roots like "C:\"
	}
	const DWORD attr = ::GetFileAttributesW(p);
	if (p.IsEmpty() || attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
		return;
	}

	m_rootFolder = p;
	CAppSettings& s = AfxGetAppSettings();
	s.strMediaBrowserRoot = m_rootFolder;
	AfxGetProfile().WriteString(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_ROOT, m_rootFolder);
	PopulateTree();
}

void CMediaBrowserWnd::BrowseForRoot()
{
	CFolderPickerDialog dialog(m_rootFolder.IsEmpty() ? CStringW() : CStringW(m_rootFolder),
		OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR, this);
	if (dialog.DoModal() == IDOK) {
		SetRootFolder(dialog.GetPathName());
	}
}

void CMediaBrowserWnd::OnDrawerContextMenu(CWnd* pWnd, CPoint point)
{
	if (point.x == -1 && point.y == -1) {
		::GetCursorPos(&point);
	}

	CMenu menu;
	VERIFY(menu.CreatePopupMenu());
	menu.AppendMenuW(MF_STRING, 1, L"设置媒体浏览器文件夹...");
	if (!m_rootFolder.IsEmpty()) {
		menu.AppendMenuW(MF_STRING, 2, L"刷新");
	}
	m_pMainFrame->SetColorMenu(menu);

	const int cmd = (int)menu.TrackPopupMenu(TPM_LEFTBUTTON | TPM_RETURNCMD, point.x, point.y, this);
	switch (cmd) {
		case 1: BrowseForRoot(); break;
		case 2: RefreshTree(); break;
	}
}

void CMediaBrowserWnd::ScaleFonts()
{
	NONCLIENTMETRICSW ncm = { sizeof(NONCLIENTMETRICSW) };
	VERIFY(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, ncm.cbSize, &ncm, 0));
	ncm.lfMessageFont.lfHeight = m_pMainFrame->ScaleSystemToMonitorY(ncm.lfMessageFont.lfHeight);

	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetFont(CFont::FromHandle((HFONT)::GetStockObject(DEFAULT_GUI_FONT)), FALSE);
	}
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
		// Note: no CoolSB on the tree. CoolSB strips WS_VSCROLL and the native
		// tree then ignores wheel/EnsureVisible/WM_VSCROLL entirely, which
		// kills all scrolling. Retain the native scrollbar.
		VERIFY(SetWindowSubclass(m_tree.m_hWnd, TreeSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this)));
		if (s.bUseDarkTheme) {
			m_tree.SetBkColor(ThemeRGB(10, 15, 20));
			m_tree.SetTextColor(ThemeRGB(165, 170, 175));
			m_tree.SetLineColor(ThemeRGB(45, 50, 55));
		} else {
			m_tree.SetBkColor(::GetSysColor(COLOR_WINDOW));
			m_tree.SetTextColor(::GetSysColor(COLOR_WINDOWTEXT));
			m_tree.SetLineColor(::GetSysColor(COLOR_BTNFACE));
		}
		m_tree.RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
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
	const int handleW = std::min<int>(m_pMainFrame->ScaleX(HANDLE_DIP), rcClient.Width());
	const CRect target(handleW, headerH, rcClient.right, std::max<int>(headerH, rcClient.bottom));
	CRect current;
	m_tree.GetWindowRect(&current);
	ScreenToClient(&current);
	if (target != current) {
		m_tree.SetWindowPos(nullptr, target.left, target.top, target.Width(), target.Height(),
			SWP_NOZORDER | SWP_NOACTIVATE);
	}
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
	if (!m_pMainFrame || !::IsWindow(m_hWnd)) return;
	const CRect anchor = m_pMainFrame->GetVideoViewRect();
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
	// Move the full-size popup; clip its visible portion to the video view.
	// Native child controls retain their size throughout the transition.
	const int width = m_motionRect.Width();
	if (width <= 0 || m_motionRect.Height() <= 0) return false;
	const double p = std::clamp(m_motionPhase, 0.0, 1.0);
	const double inv = 1.0 - p;
	const int reveal = std::clamp(static_cast<int>(width * (1.0 - inv * inv) + 0.5), 1, width);
	if (reveal == m_revealPx) return true;
	const int x = m_motionRect.right - reveal;
	const UINT flags = SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
	auto clip = [&]() {
		HRGN region = ::CreateRectRgn(0, 0, reveal, m_motionRect.Height());
		if (!region) return false;
		if (!::SetWindowRgn(m_hWnd, region, TRUE)) {
			::DeleteObject(region);
			return false;
		}
		return true;
	};
	// Shrink before moving right; move left before enlarging.
	if (m_revealPx < 0 || reveal < m_revealPx) {
		if (!clip() || !SetWindowPos(nullptr, x, m_motionRect.top, 0, 0, flags)) return false;
	} else {
		if (!SetWindowPos(nullptr, x, m_motionRect.top, 0, 0, flags) || !clip()) return false;
	}
	m_revealPx = reveal;
	return true;
}

void CMediaBrowserWnd::FinishMotion()
{
	const bool opening = m_motionOpening;
	StopMotion();
	m_revealPx = -1;
	if (!opening) {
		HideDrawer(m_manualClosing);
		return;
	}
	m_motionPhase = 1.0;
	if (m_state != MBS_PENDING_HIDE) m_state = MBS_VISIBLE;
	const CRect target = OpenRect();
	CRect current;
	GetWindowRect(&current);
	if (current != target) {
		SetWindowPos(nullptr, target.left, target.top, target.Width(), target.Height(),
			SWP_NOZORDER | SWP_NOACTIVATE);
	}
	::SetWindowRgn(m_hWnd, nullptr, TRUE);
	if (!IsWindowVisible()) ShowWindow(SW_SHOWNOACTIVATE);
	TrackCurrentPointer();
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
	if (opening && !m_pMainFrame->CanShowMediaBrowser()) return;

	if (m_motionActive) {
		// Reverse at the last presented phase, without jumping to an endpoint.
		StopMotion();
	} else if (opening) {
		UpdatePosition(); // full-size layout once, while hidden
		m_motionRect = OpenRect();
		m_motionPhase = IsDrawerVisible() ? 1.0 : 0.0;
		m_revealPx = -1;
	} else {
		m_motionRect = OpenRect();
		m_motionPhase = 1.0;
		m_revealPx = -1;
	}
	DisarmTimers();
	m_motionOpening = opening;
	m_motionActive = true;
	m_state = opening ? MBS_VISIBLE : MBS_CLOSING;

	BOOL animate = TRUE;
	::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
	if (!animate || !ApplyMotionFrame()) {
		FinishMotion();
		return;
	}
	if (opening && !IsWindowVisible()) ShowWindow(SW_SHOWNOACTIVATE);
	m_motionTime = std::chrono::steady_clock::now();
	if (!SetTimer(TIMER_MOTION, MOTION_TICK_MS, nullptr)) FinishMotion();
}

void CMediaBrowserWnd::TickMotion()
{
	if (!m_motionActive) return;
	if (!m_pMainFrame->CanShowMediaBrowser()) {
		ForceHide();
		return;
	}
	if (!m_motionOpening && !m_manualClosing && (IsCursorOverDrawer() || IsAutoHideFrozen())) {
		StartMotion(true);
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	const double elapsed = std::chrono::duration<double, std::milli>(now - m_motionTime).count();
	m_motionTime = now;
	m_motionPhase = std::clamp(m_motionPhase + (m_motionOpening ? elapsed / OPEN_MS : -elapsed / CLOSE_MS), 0.0, 1.0);
	if ((m_motionOpening && m_motionPhase >= 1.0) || (!m_motionOpening && m_motionPhase <= 0.0)) {
		FinishMotion();
		return;
	}
	if (!ApplyMotionFrame()) FinishMotion();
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
	return m_bPinned || m_bInteractionLocked || IsMouseCapturedInDrawer();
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

bool CMediaBrowserWnd::TimerExpired(const UINT_PTR /*timerId*/) const
{
	return GetTickCount64() >= m_timerDeadline;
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

void CMediaBrowserWnd::RequestShow()
{
	if (!m_pMainFrame->CanShowMediaBrowser() || ::GetCapture()) {
		MbTrace(L"RequestShow rejected");
		return;
	}
	MbTrace(L"RequestShow -> pending");

	if (m_state == MBS_VISIBLE) {
		UpdatePosition();
		return;
	}

	m_state = MBS_PENDING_SHOW;
	StartOneShotTimer(TIMER_SHOW, SHOW_DELAY_MS);
}

void CMediaBrowserWnd::RequestHide()
{
	if (m_state != MBS_VISIBLE || IsAutoHideFrozen()) {
		MbTrace(L"RequestHide rejected (state=%d frozen=%d)", (int)m_state, (int)IsAutoHideFrozen());
		return;
	}
	MbTrace(L"RequestHide -> pending");

	m_state = MBS_PENDING_HIDE;
	StartOneShotTimer(TIMER_HIDE, HIDE_DELAY_MS);
}

void CMediaBrowserWnd::HideDrawer(bool bSuppressAutoShow, bool restoreFocus)
{
	MbTrace(L"HideDrawer suppress=%d restoreFocus=%d state=%d", (int)bSuppressAutoShow, (int)restoreFocus, (int)m_state);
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
	m_motionPhase = 0.0;
	m_revealPx = -1;
	m_manualClosing = false;
	m_bOpenedByShortcut = false;
	m_bDraggingWidth = false;
	m_bInteractionLocked = false;
	if (::IsWindow(m_hWnd)) {
		if (IsMouseCapturedInDrawer()) {
			::ReleaseCapture();
		}
		if (IsWindowVisible()) ShowWindow(SW_HIDE);
		::SetWindowRgn(m_hWnd, nullptr, FALSE);
	}

	const HWND foreground = ::GetForegroundWindow();
	if (restoreFocus && bHadFocus && m_pMainFrame->GetSafeHwnd() && foreground
			&& ::GetAncestor(foreground, GA_ROOTOWNER) == m_pMainFrame->GetSafeHwnd()) {
		// Return keyboard focus so space/arrows control playback again.
		m_pMainFrame->SetFocus();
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
	if (nIDEvent == TIMER_MOTION) {
		TickMotion();
		return;
	}
	if (nIDEvent == TIMER_SHOW) {
		MbTrace(L"timer SHOW: state=%d expired=%d", (int)m_state, (int)TimerExpired(nIDEvent));
		if (m_state != MBS_PENDING_SHOW || !TimerExpired(nIDEvent)) {
			return;
		}
		KillTimer(TIMER_SHOW);
		m_timerDeadline = 0;

		CPoint pt;
		m_anchorRect = m_pMainFrame->GetVideoViewRect();
		if (!GetCursorPos(&pt) || !m_pMainFrame->CanShowMediaBrowser() || ::GetCapture() || !IsInTriggerBand(pt)) {
			m_state = MBS_HIDDEN;
			return;
		}

		m_bOpenedByShortcut = false;
		StartMotion(true);
		return;
	}

	if (nIDEvent == TIMER_HIDE) {
		MbTrace(L"timer HIDE: state=%d expired=%d", (int)m_state, (int)TimerExpired(nIDEvent));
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
		if (IsCursorOverDrawer() || (m_motionActive && m_motionOpening && PointerInOpenRect()) || IsInTriggerBand(pt)) {
			// Cursor came back (e.g. moved into a child control): stay visible.
			m_state = MBS_VISIBLE;
			TrackCurrentPointer();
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
	if (!m_motionActive) m_anchorRect = m_pMainFrame->GetVideoViewRect();

	if (!m_pMainFrame->CanShowMediaBrowser()) {
		MbTrace(L"hostmove: cannot show (state=%d)", (int)m_state);
		if (IsDrawerVisible() || m_state == MBS_PENDING_SHOW) {
			ForceHide();
		}
		return;
	}
	MbTrace(L"hostmove: state=%d inBand=%d overDrawer=%d suppress=%d shortcut=%d locked=%d",
		(int)m_state, (int)IsInTriggerBand(ptScreen), (int)IsCursorOverDrawer(),
		(int)m_bSuppressAutoShowUntilLeave, (int)m_bOpenedByShortcut, (int)m_bInteractionLocked);

	const bool inBand = IsInTriggerBand(cursor);
	const bool overDrawer = IsCursorOverDrawer() || (m_motionActive && m_motionOpening && PointerInOpenRect());

	if (m_bSuppressAutoShowUntilLeave) {
		if (m_manualClosing || cursor == m_closePointer
				|| (inBand && IsInTriggerBand(m_closePointer))) {
			return;
		}
		// If the drawer closed with the cursor already outside the band,
		// a genuine move directly into it is a new entry, not a phantom move.
		m_bSuppressAutoShowUntilLeave = false;
	}
	if (!IsDrawerVisible() && ::GetCapture()) {
		if (m_state == MBS_PENDING_SHOW) {
			DisarmTimers();
			m_state = MBS_HIDDEN;
		}
		return;
	}

	switch (m_state) {
		case MBS_HIDDEN:
			if (inBand) {
				RequestShow();
			}
			break;

		case MBS_PENDING_SHOW:
			if (!inBand) {
				// Left the band before confirmation: drop the request.
				KillTimer(TIMER_SHOW);
				m_timerDeadline = 0;
				m_state = MBS_HIDDEN;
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

void CMediaBrowserWnd::OnHostClick()
{
	// A click on the host while the drawer was opened by shortcut ends the grace period.
	if (m_bOpenedByShortcut) {
		m_bOpenedByShortcut = false;
		RecheckAutoHide();
	}
}

void CMediaBrowserWnd::ShowByShortcut()
{
	if (!::IsWindow(m_hWnd) || !m_pMainFrame->CanShowMediaBrowser()) return;
	m_manualClosing = false;
	m_bSuppressAutoShowUntilLeave = false;
	if (!m_motionActive) m_anchorRect = m_pMainFrame->GetVideoViewRect();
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
		m_tree.SendMessageW(WM_MOUSEWHEEL, MAKEWPARAM(nFlags, static_cast<WORD>(delta)), MAKELPARAM(pt.x, pt.y));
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
	if (hwnd == m_tree.m_hWnd) {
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
		OnPointerEntered(L"RecheckAutoHide");
		TrackCurrentPointer();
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
		MbTrace(L"tree wheel: delta=%d -> %d", (short)HIWORD(wp), (int)result);
		return 0;
	}
	const LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
	if (msg == WM_MOUSELEAVE || msg == WM_NCMOUSELEAVE || msg == WM_CAPTURECHANGED
			|| msg == WM_LBUTTONUP || msg == WM_NCLBUTTONUP) {
		drawer->RecheckAutoHide();
	}
	return result;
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
	if (m_manualClosing) return;
	if (r_Close.PtInRect(point)) {
		CloseByUser();
		return;
	}
	if (r_Pin.PtInRect(point)) {
		m_bPinned = !m_bPinned;
		Invalidate();
		RecheckAutoHide();
		return;
	}

	if (point.x <= m_pMainFrame->ScaleX(HANDLE_DIP) && !m_motionActive) {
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
	TrackPointer(m_hWnd);
	if (IsCursorOverDrawer()) {
		OnPointerEntered(L"drawer-move");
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
		}
		return;
	}

	CWnd::OnMouseMove(nFlags, point);
}

void CMediaBrowserWnd::OnMouseLeave()
{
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
		const int widthDIP = MulDiv(rc.Width(), 96, std::max(1, m_pMainFrame->GetDPIX()));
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
	m_bInteractionLocked = false;
	m_bSuppressAutoShowUntilLeave = false;
	m_bOpenedByShortcut = false;
	m_bRoutingWheel = false;
	m_bDraggingWidth = false;
	m_manualClosing = false;
	m_motionActive = false;
	m_motionOpening = false;
	m_motionPhase = 0.0;
	m_revealPx = -1;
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
