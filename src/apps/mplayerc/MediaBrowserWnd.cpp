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
#include <cmath>
#include "MainFrm.h"
#include "MediaBrowserWnd.h"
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
	ON_WM_CTLCOLOR()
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
		WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | WS_CLIPSIBLINGS | WS_CLIPCHILDREN
		| TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_EDITLABELS | TVS_INFOTIP,
		CRect(0, 0, 0, 0), this, 1)) {
		return -1;
	}
	m_tree.SetFont(&m_font);
	m_tree.SetItemHeight(m_pMainFrame->ScaleY(24));
	TreeView_SetExtendedStyle(m_tree.m_hWnd, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
	InitTreeIcons();
	if (!m_search.Create(WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, CRect(0,0,0,0), this, 2)
			|| !m_searchResults.Create(WS_CHILD | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
				CRect(0,0,0,0), this, 3)) return -1;
	m_search.SetFont(&m_font);
	m_searchResults.SetFont(&m_font);
	m_search.SendMessageW(EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"筛选已加载视频…"));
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
	if (m_pMainFrame->GetLoadState() == MLS_LOADED)
		m_currentPath = m_pMainFrame->GetCurFileName();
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
	m_fileWorker.Stop();
	m_fileChange.reset();
	KillTimer(TIMER_FILE_RESULT);
	KillTimer(TIMER_FILTER);
	m_searchIds.clear();
	m_searchDirty = false;
	m_filterActive = false;
	if (::IsWindow(m_search.m_hWnd)) RemoveWindowSubclass(m_search.m_hWnd, TreeSubclassProc, 1);
	if (::IsWindow(m_searchResults.m_hWnd)) RemoveWindowSubclass(m_searchResults.m_hWnd, TreeSubclassProc, 1);
	if (::IsWindow(m_tree.m_hWnd)) m_tree.SetImageList(nullptr, TVSIL_NORMAL);
	m_icons.DeleteImageList();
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

// Real directory tree: all enumeration happens in MediaBrowserModel.
namespace {
	CStringW NormalizeBrowserPath(CStringW path)
	{
		path.Trim();
		path.Replace(L'/', L'\\');
		if (path.Left(8).CompareNoCase(L"\\\\?\\UNC\\") == 0) path = L"\\\\" + path.Mid(8);
		else if (path.Left(4) == L"\\\\?\\") path = path.Mid(4);
		while (path.GetLength() > 3 && path.Right(1) == L"\\") path.Truncate(path.GetLength() - 1);
		return path;
	}

	CStringW JoinBrowserPath(const CStringW& folder, const CStringW& name)
	{
		return folder + (folder.Right(1) == L"\\" ? L"" : L"\\") + name;
	}

	bool ContainsBrowserPath(const CStringW& folder, const CStringW& path)
	{
		if (folder.CompareNoCase(path) == 0) return true;
		const CStringW prefix = folder.Right(1) == L"\\" ? folder : folder + L"\\";
		return path.GetLength() > prefix.GetLength() && path.Left(prefix.GetLength()).CompareNoCase(prefix) == 0;
	}

	CStringW RootLabel(const CStringW& path, const CStringW& name)
	{
		if (!name.IsEmpty()) return name;
		CStringW label = path.Mid(path.ReverseFind(L'\\') + 1);
		return label.IsEmpty() ? path : label;
	}

	int CALLBACK CompareRootRank(LPARAM a, LPARAM b, LPARAM)
	{
		return a < b ? -1 : a > b ? 1 : 0;
	}
}

HTREEITEM CMediaBrowserWnd::ItemById(uint64_t id) const
{
	const auto it = m_nodeItems.find(id);
	return it == m_nodeItems.end() ? nullptr : it->second;
}

HTREEITEM CMediaBrowserWnd::InsertNode(const CStringW& name, const CStringW& path,
	NodeKind kind, HTREEITEM parent, HTREEITEM after)
{
	const auto item = m_tree.InsertItem(name, parent, after);
	if (!item) return nullptr;
	if (m_icons.GetSafeHandle()) {
		const int image = kind == NodeKind::Video ? 1 : 0;
		m_tree.SetItemImage(item, image, image);
	}
	Node node;
	node.id = ++m_nextNode;
	node.path = path;
	node.kind = kind;
	if (kind == NodeKind::Video) node.state = LoadState::Loaded;
	m_nodes.emplace(item, node);
	m_nodeItems.emplace(node.id, item);
	if (kind != NodeKind::Video) {
		SetStatus(item, L"展开以加载");
	} else if (!m_currentPath.IsEmpty() && path.CompareNoCase(m_currentPath) == 0) {
		m_tree.SetItemState(item, TVIS_BOLD, TVIS_BOLD);
		m_highlighted.insert(item);
	}
	if (m_filterActive && kind == NodeKind::Video) m_searchDirty = true;
	return item;
}

void CMediaBrowserWnd::SetStatus(HTREEITEM item, LPCWSTR text)
{
	auto it = m_nodes.find(item);
	if (it == m_nodes.end()) return;
	const HTREEITEM old = it->second.status;
	if (old && text) {
		m_tree.SetItemText(old, text);
		return;
	}
	it->second.status = nullptr;
	if (old) m_tree.DeleteItem(old);
	if (text) it->second.status = m_tree.InsertItem(text, item, TVI_LAST);
}

void CMediaBrowserWnd::PopulateTree()
{
	m_tree.DeleteAllItems();
	m_nodes.clear();
	m_nodeItems.clear();
	m_hint = nullptr;
	auto& roots = AfxGetAppSettings().mediaBrowserRoots;
	for (size_t i = 0; i < roots.size(); ++i) {
		auto& root = roots[i];
		root.first = NormalizeBrowserPath(root.first);
		const auto item = InsertNode(RootLabel(root.first, root.second), root.first, NodeKind::Root, TVI_ROOT);
		if (item) m_tree.SetItemData(item, i + 1);
	}
	if (roots.empty()) m_hint = m_tree.InsertItem(L"＋ 添加媒体文件夹");
}

void CMediaBrowserWnd::QueueScan(HTREEITEM item, bool background)
{
	auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind == NodeKind::Video
			|| it->second.state == LoadState::Loading || !IsDrawerVisible()) return;
	auto& node = it->second;
	if (background && node.lastScan && GetTickCount64() - node.lastScan < 2000) return;
	CMediaBrowserModel::Request request;
	request.background = background;
	request.node = node.id;
	request.serial = ++m_nextSerial;
	request.path = node.path.GetString();
	// Snapshot the current video associations on the UI thread.
	for (const auto& format : AfxGetAppSettings().m_Formats) {
		if (format.GetFileType() != TVideo) continue;
		const CStringW exts = format.GetExts();
		int pos = 0;
		while (pos >= 0) {
			CStringW ext = exts.Tokenize(L" ", pos);
			ext.TrimLeft(L'.').MakeLower();
			if (!ext.IsEmpty()) request.videoExtensions.emplace(ext.GetString());
		}
	}
	request.videoExtensions.emplace(L"iso"); // native OpenCurPlaylistItem supports ISO
	node.serial = request.serial;
	node.state = LoadState::Loading;
	SetStatus(item, L"正在加载…");
	if (!m_model.Submit(std::move(request))) {
		node.state = LoadState::Failed;
		SetStatus(item, L"无法启动扫描，按 F5 重试");
	}
}

LRESULT CMediaBrowserWnd::OnScanReady(WPARAM, LPARAM)
{
	const std::weak_ptr<int> session = m_windowSession;
	for (auto& result : m_model.TakeResults()) {
		const auto item = ItemById(result.node);
		const auto it = m_nodes.find(item);
		if (it != m_nodes.end() && it->second.serial == result.serial) {
			TryPlayResult(result);
			if (session.expired()) return 0;
			m_scanResults.push_back(std::move(result));
		}
	}
	ScheduleTreeUpdate();
	return 0;
}

void CMediaBrowserWnd::ScheduleTreeUpdate()
{
	if (!m_treeUpdateArmed && IsDrawerVisible() && !m_motionActive
			&& !m_menuActive && !m_labelEditing && !m_fileOperationActive && (m_apply || !m_scanResults.empty())) {
		m_treeUpdateArmed = SetTimer(TIMER_TREE_UPDATE, 10, nullptr) != 0;
	}
}

void CMediaBrowserWnd::StopTreeUpdate()
{
	if (m_treeUpdateArmed && ::IsWindow(m_hWnd)) KillTimer(TIMER_TREE_UPDATE);
	m_treeUpdateArmed = false;
}

void CMediaBrowserWnd::FinishDirectory(HTREEITEM item, bool success)
{
	auto it = m_nodes.find(item);
	if (it == m_nodes.end()) return;
	const uint64_t id = it->second.id;
	it->second.state = success ? LoadState::Loaded : LoadState::Failed;
	it->second.lastScan = GetTickCount64();
	if (success) {
		SetStatus(item, nullptr);
		if (!m_tree.GetChildItem(item)) SetStatus(item, L"（空文件夹）");
	}
	if (m_playIntent && m_playIntent->parent == id) {
		auto intent = std::move(m_playIntent);
		if (success) ExecuteFolderPlay(item, intent->mode, intent->selected);
	}
	ContinueRestore();
	if (m_locatePending) ContinueLocate();
	UpdateWatch();
}

void CMediaBrowserWnd::ApplyTreeBatch()
{
	if (!IsDrawerVisible() || m_motionActive || m_menuActive || m_labelEditing || m_fileOperationActive) {
		StopTreeUpdate();
		return;
	}
	if (m_apply) {
		const auto item = ItemById(m_apply->result.node);
		const auto it = m_nodes.find(item);
		if (it == m_nodes.end() || it->second.serial != m_apply->result.serial)
			m_apply.reset();
	}
	while (!m_apply && !m_scanResults.empty()) {
		auto result = std::move(m_scanResults.front());
		m_scanResults.pop_front();
		const auto item = ItemById(result.node);
		auto it = m_nodes.find(item);
		if (it == m_nodes.end() || it->second.serial != result.serial) continue;
		if (result.error != ERROR_SUCCESS) {
			CStringW error;
			error.Format(L"无法访问（%lu），按 F5 重试", result.error);
			SetStatus(item, error);
			FinishDirectory(item, false); // keep any cached children
			continue;
		}
		m_apply = std::make_unique<ApplyJob>();
		m_apply->result = std::move(result);
		m_apply->collect = m_tree.GetChildItem(item);
	}
	if (!m_apply) {
		StopTreeUpdate();
		return;
	}

	const auto item = ItemById(m_apply->result.node);
	auto& job = *m_apply;
	const CStringW folder = m_nodes.at(item).path;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
	unsigned count = 0;
	const HTREEITEM first = m_tree.GetFirstVisibleItem();
	m_tree.SetRedraw(FALSE);
	while (count++ < 100 && std::chrono::steady_clock::now() < deadline) {
		// First index the current children in small batches. Existing handles
		// are retained, so selection, expansion and scroll survive refresh.
		if (!job.collected) {
			if (job.collect) {
				const auto child = job.collect;
				job.collect = m_tree.GetNextSiblingItem(child);
				const auto old = m_nodes.find(child);
				if (old != m_nodes.end()) {
					const CStringW name = old->second.path.Mid(old->second.path.ReverseFind(L'\\') + 1);
					job.existing.emplace(name.GetString(), child);
				}
				continue;
			}
			job.collected = true;
			continue;
		}
		if (job.index < job.result.entries.size()) {
			const auto& entry = job.result.entries[job.index++];
			const auto kind = entry.folder ? NodeKind::Folder : NodeKind::Video;
			const auto old = job.existing.find(entry.name);
			HTREEITEM child = nullptr;
			if (old != job.existing.end()) {
				child = old->second;
				job.existing.erase(old);
				if (m_nodes.at(child).kind != kind) {
					m_tree.DeleteItem(child);
					child = nullptr;
				}
			}
			if (!child) child = InsertNode(entry.name.c_str(), JoinBrowserPath(folder, entry.name.c_str()), kind, item, job.after);
			if (child) {
				job.after = child;
				if (!m_selectAfterRefresh.IsEmpty() && m_nodes.at(child).path.CompareNoCase(m_selectAfterRefresh) == 0) {
					m_tree.SelectItem(child);
					m_tree.EnsureVisible(child);
					m_selectAfterRefresh.Empty();
				}
			}
			continue;
		}
		if (!job.existing.empty()) {
			auto old = job.existing.begin();
			const auto child = old->second;
			job.existing.erase(old);
			m_tree.DeleteItem(child);
			continue;
		}
		break;
	}
	const bool done = job.collected && job.index == job.result.entries.size() && job.existing.empty();
	if (first && m_nodes.count(first) && first != m_tree.GetFirstVisibleItem())
		m_tree.Select(first, TVGN_FIRSTVISIBLE);
	m_tree.SetRedraw(TRUE);
	if (m_filterActive) m_tree.ShowWindow(SW_HIDE); // WM_SETREDRAW may restore WS_VISIBLE
	m_tree.Invalidate(FALSE);

	if (done) {
		m_apply.reset();
		FinishDirectory(item, true);
		ScheduleFilter();
	}
	if (!m_apply && m_scanResults.empty()) StopTreeUpdate();
}

void CMediaBrowserWnd::OnTreeInfoTip(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* tip = reinterpret_cast<NMTVGETINFOTIP*>(pNMHDR);
	const auto it = m_nodes.find(tip->hItem);
	if (it != m_nodes.end() && tip->pszText && tip->cchTextMax > 0) {
		CStringW info = it->second.path;
		CStringW key = it->second.path;
		key.MakeLower();
		const auto history = m_historyPositions.find(key.GetString());
		if (history != m_historyPositions.end()) {
			const auto seconds = history->second / 10000000;
			CStringW position;
			position.Format(L"\n上次播放位置：%lld:%02lld:%02lld", seconds / 3600, seconds / 60 % 60, seconds % 60);
			info += position;
		}
		wcsncpy_s(tip->pszText, tip->cchTextMax, info.GetString(), _TRUNCATE);
	}
	*pResult = 0;
}

void CMediaBrowserWnd::OnTreeDelete(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* notification = reinterpret_cast<NMTREEVIEW*>(pNMHDR);
	const auto it = m_nodes.find(notification->itemOld.hItem);
	if (it != m_nodes.end()) {
		const auto id = it->second.id;
		if (it->second.state == LoadState::Loading) m_model.Cancel(id);
		m_nodeItems.erase(id);
		m_watchDirty.erase(id);
		m_highlighted.erase(notification->itemOld.hItem);
		if (m_filterActive && it->second.kind == NodeKind::Video) m_searchDirty = true;
		m_nodes.erase(it);
		if (m_playIntent && m_playIntent->parent == id) m_playIntent.reset();
	}
	*pResult = 0;
}

void CMediaBrowserWnd::OnTreeItemExpanding(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* notification = reinterpret_cast<NMTREEVIEW*>(pNMHDR);
	*pResult = 0;
	if (notification->action & TVE_EXPAND) {
		const auto it = m_nodes.find(notification->itemNew.hItem);
		if (it != m_nodes.end() && it->second.state != LoadState::Loaded) QueueScan(it->first);
	}
}

void CMediaBrowserWnd::OnTreeItemExpanded(NMHDR*, LRESULT* result)
{
	*result = 0;
	UpdateWatch();
}

void CMediaBrowserWnd::OnDrawerOpened()
{
	if (m_fileOperationActive) return;
	if (!m_openSession) {
		m_openSession = true;
		if (m_firstOpen) {
			m_firstOpen = false;
			const auto root = m_tree.GetRootItem();
			if (root && m_nodes.count(root)) m_tree.Expand(root, TVE_EXPAND);
		} else {
			RefreshTree(true, false);
		}
	}
	RefreshHistory();
	if (m_highlightDirty) UpdateHighlight();
	ContinueRestore();
	if (m_locatePending) ContinueLocate();
	ScheduleTreeUpdate();
	ScheduleFilter();
	UpdateWatch();
	if (!m_watchDirty.empty()) SetTimer(TIMER_WATCH_REFRESH, 350, nullptr);
}

void CMediaBrowserWnd::RefreshTree(bool all, bool force)
{
	if (!IsDrawerVisible()) return;
	if (!all) {
		auto selected = m_tree.GetSelectedItem();
		auto it = m_nodes.find(selected);
		if (it == m_nodes.end() || it->second.kind == NodeKind::Video) selected = selected ? m_tree.GetParentItem(selected) : nullptr;
		if (selected && m_nodes.count(selected)) {
			QueueScan(selected);
			return;
		}
	}
	// Refresh visible expanded directories and their ancestors, not every
	// previously visited directory on a potentially disconnected drive.
	std::set<HTREEITEM> folders;
	auto row = m_tree.GetFirstVisibleItem();
	for (unsigned i = 0; row && i <= m_tree.GetVisibleCount(); ++i, row = m_tree.GetNextVisibleItem(row)) {
		for (auto parent = row; parent; parent = m_tree.GetParentItem(parent)) {
			if (m_tree.GetItemState(parent, TVIS_EXPANDED) & TVIS_EXPANDED) folders.insert(parent);
		}
	}
	for (const auto folder : folders) QueueScan(folder, !force);
}

void CMediaBrowserWnd::AddRootFolder(const CStringW& path)
{
	const auto p = NormalizeBrowserPath(path);
	if (p.IsEmpty()) return;
	auto& s = AfxGetAppSettings();
	for (const auto& root : s.mediaBrowserRoots) {
		if (root.first.CompareNoCase(p) == 0) {
			for (const auto& pair : m_nodes) if (pair.second.kind == NodeKind::Root && pair.second.path.CompareNoCase(p) == 0) {
				m_tree.SelectItem(pair.first);
				m_tree.Expand(pair.first, TVE_EXPAND);
				break;
			}
			return;
		}
	}
	if (s.mediaBrowserRoots.size() >= 256) return;
	if (m_hint) {
		m_tree.DeleteItem(m_hint);
		m_hint = nullptr;
	}
	s.mediaBrowserRoots.emplace_back(p, CStringW());
	const auto item = InsertNode(RootLabel(p, CStringW()), p, NodeKind::Root, TVI_ROOT);
	if (item) {
		m_tree.SetItemData(item, s.mediaBrowserRoots.size());
		m_tree.SelectItem(item);
		m_tree.Expand(item, TVE_EXPAND);
		QueueScan(item);
	}
	s.SaveMediaBrowserRoots();
}

void CMediaBrowserWnd::BrowseForRoot()
{
	const std::weak_ptr<int> session = m_windowSession;
	m_menuActive = true;
	const auto& roots = AfxGetAppSettings().mediaBrowserRoots;
	CFolderPickerDialog dialog(roots.empty() ? CStringW() : roots.back().first,
		OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR, this);
	const auto answer = dialog.DoModal();
	if (session.expired()) return;
	if (answer == IDOK) AddRootFolder(dialog.GetPathName());
	m_menuActive = false;
	ScheduleTreeUpdate();
	RecheckAutoHide();
}

void CMediaBrowserWnd::RemoveRoot(HTREEITEM item)
{
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind != NodeKind::Root) return;
	auto& s = AfxGetAppSettings();
	const CStringW path = it->second.path;
	auto& roots = s.mediaBrowserRoots;
	roots.erase(std::remove_if(roots.begin(), roots.end(), [&](const auto& root) {
		return root.first.CompareNoCase(path) == 0;
	}), roots.end());
	m_tree.DeleteItem(item); // Never delete anything from the filesystem.
	ScheduleFilter();
	UpdateWatch();
	for (auto root = m_tree.GetRootItem(); root; root = m_tree.GetNextSiblingItem(root)) {
		for (size_t i = 0; i < roots.size(); ++i)
			if (m_nodes.at(root).path.CompareNoCase(roots[i].first) == 0) m_tree.SetItemData(root, i + 1);
	}
	if (roots.empty()) m_hint = m_tree.InsertItem(L"＋ 添加媒体文件夹");
	s.SaveMediaBrowserRoots();
}

void CMediaBrowserWnd::MoveRoot(HTREEITEM item, int delta)
{
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind != NodeKind::Root) return;
	auto& s = AfxGetAppSettings();
	auto& roots = s.mediaBrowserRoots;
	const int index = static_cast<int>(m_tree.GetItemData(item)) - 1;
	const int dest = index + delta;
	if (index < 0 || index >= static_cast<int>(roots.size()) || dest < 0 || dest >= static_cast<int>(roots.size())) return;
	std::swap(roots[index], roots[dest]);
	for (auto root = m_tree.GetRootItem(); root; root = m_tree.GetNextSiblingItem(root)) {
		for (size_t i = 0; i < roots.size(); ++i)
			if (m_nodes.at(root).path.CompareNoCase(roots[i].first) == 0) m_tree.SetItemData(root, i + 1);
	}
	TVSORTCB sort{};
	sort.hParent = TVI_ROOT;
	sort.lpfnCompare = CompareRootRank;
	m_tree.SortChildrenCB(&sort);
	s.SaveMediaBrowserRoots();
}

void CMediaBrowserWnd::OnTreeBeginLabelEdit(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* notification = reinterpret_cast<NMTVDISPINFO*>(pNMHDR);
	const auto it = m_nodes.find(notification->item.hItem);
	m_labelEditing = !m_fileOperationActive && it != m_nodes.end()
		&& (it->second.kind == NodeKind::Root || it->second.kind == NodeKind::Video);
	*pResult = m_labelEditing ? FALSE : TRUE;
}

void CMediaBrowserWnd::OnTreeEndLabelEdit(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* notification = reinterpret_cast<NMTVDISPINFO*>(pNMHDR);
	*pResult = FALSE;
	const auto it = m_nodes.find(notification->item.hItem);
	if (notification->item.pszText && it != m_nodes.end() && it->second.kind == NodeKind::Root) {
		CStringW name = notification->item.pszText;
		name.Trim();
		auto& s = AfxGetAppSettings();
		for (auto& root : s.mediaBrowserRoots) if (!name.IsEmpty() && root.first.CompareNoCase(it->second.path) == 0) {
			root.second = notification->item.pszText;
			*pResult = TRUE; // let the native edit control commit the label
			s.SaveMediaBrowserRoots();
			break;
		}
	} else if (notification->item.pszText && it != m_nodes.end() && it->second.kind == NodeKind::Video) {
		// Do not perform shell operations or delete the edit control while
		// processing TVN_ENDLABELEDIT. Defer using a stable node ID.
		const CStringW name = notification->item.pszText;
		if (!name.IsEmpty() && name != m_tree.GetItemText(notification->item.hItem)) {
			m_renameNode = it->second.id;
			m_renameName = name;
			if (!PostMessageW(WM_RENAME_READY)) {
				m_renameNode = 0;
				m_renameName.Empty();
			}
		}
	}
	m_labelEditing = false;
	if (m_highlightDirty && !m_motionActive && IsDrawerVisible()) UpdateHighlight();
	ScheduleTreeUpdate();
	RecheckAutoHide();
}

LRESULT CMediaBrowserWnd::OnRenameReady(WPARAM, LPARAM)
{
	const auto id = m_renameNode;
	const CStringW name = m_renameName;
	m_renameNode = 0;
	m_renameName.Empty();
	if (id && !name.IsEmpty() && IsDrawerVisible()) ExecuteFileChange(id, name, false);
	return 0;
}

void CMediaBrowserWnd::DeleteVideo(HTREEITEM item, bool playNext)
{
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind != NodeKind::Video) return;
	ExecuteFileChange(it->second.id, CStringW(), playNext);
}

void CMediaBrowserWnd::InvalidateFolder(HTREEITEM item)
{
	auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind == NodeKind::Video) return;
	const uint64_t id = it->second.id;
	m_model.Cancel(id);
	it->second.serial = ++m_nextSerial;
	it->second.state = LoadState::Unloaded;
	m_scanResults.erase(std::remove_if(m_scanResults.begin(), m_scanResults.end(), [id](const auto& r) {
		return r.node == id;
	}), m_scanResults.end());
	if (m_apply && m_apply->result.node == id) m_apply.reset();
	if (m_playIntent && m_playIntent->parent == id) m_playIntent.reset();
	if (IsDrawerVisible()) QueueScan(item);
}

void CMediaBrowserWnd::UpdateFileNodes(const CStringW& oldPath, const CStringW& newPath)
{
	std::vector<HTREEITEM> removed;
	std::set<HTREEITEM> parents;
	for (const auto& pair : m_nodes) {
		if (pair.second.kind == NodeKind::Video && pair.second.path.CompareNoCase(oldPath) == 0) {
			removed.push_back(pair.first);
			parents.insert(m_tree.GetParentItem(pair.first));
		}
	}
	// Invalidate before deleting handles that an incremental scan may have
	// indexed. Never let a pre-operation result resurrect the old file.
	for (auto parent : parents) InvalidateFolder(parent);
	if (!newPath.IsEmpty()) m_selectAfterRefresh = newPath;
	for (auto item : removed) if (m_nodes.count(item)) m_tree.DeleteItem(item);
	ScheduleFilter();
}

void CMediaBrowserWnd::ReopenBrowserFile(const CStringW& path, REFERENCE_TIME position)
{
	if (path.IsEmpty() || m_pMainFrame->GetLoadState() != MLS_CLOSED) return;
	auto& playlist = m_pMainFrame->m_wndPlaylistBar;
	if (playlist.GetCurFileName().CompareNoCase(path) != 0 && !playlist.SelectFileInPlaylist(path)) {
		// Restoring an external file must not replace an unrelated active tab.
		auto data = std::make_unique<OpenFileData>();
		data->fi = path;
		data->rtStart = position;
		m_pMainFrame->OpenMedia(std::move(data));
		return;
	}
	m_pMainFrame->OpenCurPlaylistItem(position);
}

void CMediaBrowserWnd::ExecuteFileChange(uint64_t id, const CStringW& newName, bool playNext)
{
	if (m_fileOperationActive) return;
	const auto item = ItemById(id);
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.kind != NodeKind::Video) return;
	const CStringW path = it->second.path;
	const bool deleting = newName.IsEmpty();
	if (!deleting && !MediaBrowserFileOps::ValidRename(path, newName)) {
		::MessageBoxW(m_pMainFrame->m_hWnd, L"文件名无效，或修改了文件扩展名。", L"媒体浏览器", MB_OK | MB_ICONINFORMATION);
		return;
	}
	auto* frame = m_pMainFrame;
	if (frame->GetLoadState() == MLS_LOADING || frame->GetLoadState() == MLS_CLOSING) {
		::MessageBoxW(frame->m_hWnd, L"媒体正在打开或关闭，请在操作完成后重试。", L"媒体浏览器", MB_OK | MB_ICONINFORMATION);
		return;
	}
	const std::weak_ptr<int> session = m_windowSession;
	m_fileOperationActive = true;
	StopTreeUpdate();
	m_playIntent.reset();
	if (deleting) {
		CStringW message = L"将以下视频移入回收站？\n\n" + path;
		if (playNext) message += L"\n\n如果正在播放此视频，成功后播放下一项。";
		const auto answer = ::MessageBoxW(frame->m_hWnd, message, L"媒体浏览器", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
		if (session.expired()) return;
		if (answer != IDYES) {
			EndFileChange();
			return;
		}
	}
	if (!::IsWindow(m_hWnd) || !ItemById(id) || frame->GetLoadState() == MLS_LOADING || frame->GetLoadState() == MLS_CLOSING) {
		EndFileChange();
		return;
	}
	// Capture the intended sibling before changing the tree, without probing
	// media or recursively enumerating directories on the UI thread.
	CStringW sibling;
	if (deleting && playNext) {
		for (auto next = m_tree.GetNextSiblingItem(item); next; next = m_tree.GetNextSiblingItem(next)) {
			const auto n = m_nodes.find(next);
			if (n != m_nodes.end() && n->second.kind == NodeKind::Video) {
				sibling = n->second.path;
				break;
			}
		}
	}
	CStringW playing;
	if (frame->GetLoadState() == MLS_LOADED) {
		playing = NormalizeBrowserPath(frame->GetCurFileName());
		if (playing.IsEmpty()) playing = NormalizeBrowserPath(frame->m_wndPlaylistBar.GetCurFileName());
	}
	const bool current = !playing.IsEmpty() && playing.CompareNoCase(path) == 0;
	const REFERENCE_TIME position = current ? frame->GetPos() : INVALID_TIME;
	if (current) frame->CloseMedia();
	if (session.expired()) return;
	if (current && frame->GetLoadState() != MLS_CLOSED) {
		EndFileChange();
		return;
	}

	auto change = std::make_unique<FileChange>();
	change->path = path;
	change->sibling = sibling;
	change->current = current;
	change->position = position;
	change->deleting = deleting;
	change->playNext = playNext;
	change->playbackGeneration = m_playbackGeneration;
	m_fileChange = std::move(change);
	if (!m_fileWorker.Submit(frame->m_hWnd, path, newName, AfxGetAppSettings().bMediaBrowserRenameSubtitles)) {
		m_fileChange.reset();
		if (current) ReopenBrowserFile(path, position);
		if (!session.expired()) EndFileChange();
		return;
	}
	// Active only during an explicit file command. Also recovers from a
	// failed/late wakeup without a permanently locked drawer.
	SetTimer(TIMER_FILE_RESULT, 100, nullptr);
}

void CMediaBrowserWnd::EndFileChange()
{
	m_fileOperationActive = false;
	if (IsDrawerVisible()) {
		if (!m_openSession && !m_motionActive) OnDrawerOpened();
		if (m_highlightDirty) UpdateHighlight();
		if (m_locatePending) ContinueLocate();
		ContinueRestore();
		ScheduleTreeUpdate();
		ScheduleFilter();
		UpdateWatch();
		if (!m_watchDirty.empty()) SetTimer(TIMER_WATCH_REFRESH, 350, nullptr);
		RecheckAutoHide();
	}
}

LRESULT CMediaBrowserWnd::OnFileReady(WPARAM, LPARAM)
{
	FinishFileChange();
	return 0;
}

void CMediaBrowserWnd::FinishFileChange()
{
	auto completion = m_fileWorker.TakeResult();
	if (!completion || !m_fileChange) return;
	KillTimer(TIMER_FILE_RESULT);
	const auto change = std::move(m_fileChange);
	const std::weak_ptr<int> session = m_windowSession;
	const auto& result = completion->result;
	auto* frame = m_pMainFrame;
	const bool restore = change->current && change->playbackGeneration == m_playbackGeneration
		&& frame->GetLoadState() == MLS_CLOSED;
	if (!result.ok()) {
		if (restore) ReopenBrowserFile(change->path, change->position);
		if (session.expired()) return;
		if (!result.cancelled) {
			CStringW detail;
			const DWORD code = HRESULT_FACILITY(result.hr) == FACILITY_WIN32 ? HRESULT_CODE(result.hr) : result.hr;
			LPWSTR systemMessage = nullptr;
			if (::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
					nullptr, code, 0, reinterpret_cast<LPWSTR>(&systemMessage), 0, nullptr)) {
				detail = systemMessage;
				::LocalFree(systemMessage);
				detail.Trim();
			} else detail.Format(L"0x%08lX", static_cast<unsigned long>(result.hr));
			CStringW error = L"文件操作未完成：\n" + detail + L"\n\n" + change->path;
			if (result.rollbackIncomplete) error += L"\n\n部分字幕未能恢复原名，请检查同目录文件。";
			::MessageBoxW(frame->m_hWnd, error, L"媒体浏览器", MB_OK | MB_ICONERROR);
		}
		if (!session.expired()) EndFileChange();
		return;
	}
	const CStringW destination = completion->destination;
	const CStringW successor = frame->m_wndPlaylistBar.ApplyMediaBrowserFileChange(
		change->path, destination, restore && change->playNext);
	UpdateFileNodes(change->path, destination);
	if (restore) {
		if (!change->deleting) ReopenBrowserFile(destination, change->position);
		else if (change->playNext) ReopenBrowserFile(successor.IsEmpty() ? change->sibling : successor, INVALID_TIME);
	}
	if (!session.expired()) EndFileChange();
}

void CMediaBrowserWnd::QueuePlayback(const std::vector<CStringW>& files, PlayMode mode, const CStringW& start)
{
	if (files.empty() || m_fileOperationActive) return;
	const bool replace = mode != PlayMode::Next && mode != PlayMode::Append;
	if (m_pMainFrame->m_wndPlaylistBar.QueueMediaBrowserFiles(files, replace, mode == PlayMode::Next, start) && replace)
		m_pMainFrame->OpenCurPlaylistItem();
}

void CMediaBrowserWnd::ExecuteFolderPlay(HTREEITEM folder, PlayMode mode, const CStringW& selected)
{
	std::vector<CStringW> files;
	bool include = mode != PlayMode::FromHere;
	for (auto child = m_tree.GetChildItem(folder); child; child = m_tree.GetNextSiblingItem(child)) {
		const auto it = m_nodes.find(child);
		if (it == m_nodes.end() || it->second.kind != NodeKind::Video) continue;
		if (it->second.path.CompareNoCase(selected) == 0) include = true;
		if (include) files.push_back(it->second.path);
	}
	if (mode == PlayMode::Siblings && std::none_of(files.begin(), files.end(), [&](const auto& path) {
		return path.CompareNoCase(selected) == 0;
	})) return;
	QueuePlayback(files, mode, mode == PlayMode::Siblings ? selected : CStringW());
}

void CMediaBrowserWnd::TryPlayResult(const CMediaBrowserModel::Result& result)
{
	if (!m_playIntent || m_playIntent->parent != result.node) return;
	const auto item = ItemById(result.node);
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end() || it->second.serial != result.serial) return;
	auto intent = std::move(m_playIntent);
	if (result.error != ERROR_SUCCESS) return;
	std::vector<CStringW> files;
	bool include = intent->mode != PlayMode::FromHere;
	bool foundSelected = false;
	for (const auto& entry : result.entries) {
		if (entry.folder) continue;
		const auto path = JoinBrowserPath(it->second.path, entry.name.c_str());
		if (path.CompareNoCase(intent->selected) == 0) {
			include = true;
			foundSelected = true;
		}
		if (include) files.push_back(path);
	}
	if (intent->mode == PlayMode::Siblings && !foundSelected) return;
	QueuePlayback(files, intent->mode, intent->mode == PlayMode::Siblings ? intent->selected : CStringW());
}

void CMediaBrowserWnd::PlayNode(HTREEITEM item, PlayMode mode)
{
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end()) return;
	m_playIntent.reset();
	const bool video = it->second.kind == NodeKind::Video;
	const CStringW path = it->second.path;
	if (video && (mode == PlayMode::Single || mode == PlayMode::Next || mode == PlayMode::Append)) {
		QueuePlayback({path}, mode, path);
		return;
	}
	const auto folder = video ? m_tree.GetParentItem(item) : item;
	auto parent = m_nodes.find(folder);
	if (parent == m_nodes.end()) return;
	if (parent->second.state == LoadState::Loaded) {
		ExecuteFolderPlay(folder, mode, video ? path : CStringW());
	} else {
		m_playIntent = std::make_unique<PlayIntent>();
		m_playIntent->parent = parent->second.id;
		m_playIntent->mode = mode;
		m_playIntent->selected = video ? path : CStringW();
		m_tree.Expand(folder, TVE_EXPAND);
		QueueScan(folder);
		if (parent->second.state == LoadState::Failed) {
			m_playIntent.reset();
		} else if (m_apply && m_apply->result.node == parent->second.id) {
			TryPlayResult(m_apply->result);
		} else {
			for (const auto& result : m_scanResults) {
				if (result.node == parent->second.id) { TryPlayResult(result); break; }
			}
		}
	}
}

void CMediaBrowserWnd::OnTreeDblclk(NMHDR*, LRESULT* pResult)
{
	*pResult = TRUE;
	CPoint point;
	if (!GetCursorPos(&point)) return;
	m_tree.ScreenToClient(&point);
	UINT flags = 0;
	const auto item = m_tree.HitTest(point, &flags);
	if (!item || !(flags & TVHT_ONITEM)) return;
	if (item == m_hint) {
		BrowseForRoot();
		return;
	}
	const auto it = m_nodes.find(item);
	if (it == m_nodes.end()) return;
	m_tree.SelectItem(item);
	if (it->second.kind == NodeKind::Video) {
		PlayNode(item, AfxGetAppSettings().bMediaBrowserPlaySiblings ? PlayMode::Siblings : PlayMode::Single);
	} else {
		m_tree.Expand(item, TVE_TOGGLE);
	}
}

void CMediaBrowserWnd::OnPlaybackChanged(const CStringW& path)
{
	if (!::IsWindow(m_hWnd)) return;
	const CStringW current = NormalizeBrowserPath(path);
	if (current.CompareNoCase(m_currentPath) == 0) return;
	m_currentPath = current;
	m_highlightDirty = true;
	m_locatePending = AfxGetAppSettings().bMediaBrowserFollowPlayback && !current.IsEmpty();
	m_locateRetried.clear();
	if (IsDrawerVisible() && !m_motionActive && !m_menuActive && !m_labelEditing && !m_fileOperationActive) {
		UpdateHighlight();
		if (m_locatePending) ContinueLocate();
	}
}

void CMediaBrowserWnd::UpdateHighlight()
{
	for (const auto item : m_highlighted) {
		if (m_nodes.count(item)) m_tree.SetItemState(item, 0, TVIS_BOLD);
	}
	m_highlighted.clear();
	if (!m_currentPath.IsEmpty()) {
		for (const auto& pair : m_nodes) {
			if (pair.second.kind == NodeKind::Video && pair.second.path.CompareNoCase(m_currentPath) == 0) {
				m_tree.SetItemState(pair.first, TVIS_BOLD, TVIS_BOLD);
				m_highlighted.insert(pair.first);
			}
		}
	}
	m_highlightDirty = false;
}

void CMediaBrowserWnd::LocateCurrent()
{
	if (m_filterActive) m_search.SetWindowTextW(L"");
	CancelRestore();
	m_locatePending = !m_currentPath.IsEmpty();
	m_locateRetried.clear();
	ContinueLocate();
}

HTREEITEM CMediaBrowserWnd::FindOrLoadPath(const CStringW& path, std::set<uint64_t>& retried, bool& waiting)
{
	waiting = false;
	HTREEITEM item = nullptr;
	int longest = 0;
	for (auto root = m_tree.GetRootItem(); root; root = m_tree.GetNextSiblingItem(root)) {
		const auto it = m_nodes.find(root);
		if (it != m_nodes.end() && ContainsBrowserPath(it->second.path, path) && it->second.path.GetLength() > longest) {
			item = root;
			longest = it->second.path.GetLength();
		}
	}
	while (item) {
		const auto& node = m_nodes.at(item);
		if (node.path.CompareNoCase(path) == 0) return item;
		if (!(m_tree.GetItemState(item, TVIS_EXPANDED) & TVIS_EXPANDED)) m_tree.Expand(item, TVE_EXPAND);
		HTREEITEM next = nullptr;
		for (auto child = m_tree.GetChildItem(item); child; child = m_tree.GetNextSiblingItem(child)) {
			const auto it = m_nodes.find(child);
			if (it != m_nodes.end() && ContainsBrowserPath(it->second.path, path)) {
				next = child;
				break;
			}
		}
		if (next) { item = next; continue; }
		if (node.state == LoadState::Loading) { waiting = true; return nullptr; }
		if (node.state == LoadState::Failed) break;
		if (retried.insert(node.id).second) {
			QueueScan(item);
			if (node.state == LoadState::Loading) { waiting = true; return nullptr; }
		}
		break;
	}
	return nullptr;
}

void CMediaBrowserWnd::ContinueLocate()
{
	if (!m_locatePending || !IsDrawerVisible() || m_motionActive || m_menuActive || m_labelEditing || m_fileOperationActive) return;
	bool waiting = false;
	const auto item = FindOrLoadPath(m_currentPath, m_locateRetried, waiting);
	if (item) {
		m_tree.SelectItem(item);
		m_tree.EnsureVisible(item);
		UpdateWatch();
	}
	m_locatePending = waiting;
}

void CMediaBrowserWnd::LoadBrowseState()
{
	CancelRestore();
	auto& profile = AfxGetProfile();
	int count = 0;
	profile.ReadInt(IDS_R_SETTINGS, L"MediaBrowserExpandedCount", count, 0, 64);
	for (int i = 0; i < count; ++i) {
		CStringW key, path;
		key.Format(L"MediaBrowserExpanded%d", i);
		if (profile.ReadString(IDS_R_SETTINGS, key, path) && !path.IsEmpty())
			m_restorePaths.emplace_back(NormalizeBrowserPath(path));
	}
	profile.ReadString(IDS_R_SETTINGS, L"MediaBrowserLastSelection", m_restoreSelection);
	profile.ReadString(IDS_R_SETTINGS, L"MediaBrowserFirstVisible", m_restoreTop);
}

void CMediaBrowserWnd::SaveBrowseState()
{
	// Do not overwrite a saved session if the drawer never opened, or if
	// a slow directory prevented the original session from being restored.
	if (m_firstOpen || !::IsWindow(m_tree.m_hWnd) || !m_restorePaths.empty()
			|| !m_restoreSelection.IsEmpty() || !m_restoreTop.IsEmpty()) return;
	std::vector<CStringW> expanded;
	for (const auto& pair : m_nodes) {
		if (pair.second.kind != NodeKind::Video && (m_tree.GetItemState(pair.first, TVIS_EXPANDED) & TVIS_EXPANDED))
			expanded.push_back(pair.second.path);
	}
	std::sort(expanded.begin(), expanded.end(), [](const CStringW& a, const CStringW& b) {
		if (a.GetLength() != b.GetLength()) return a.GetLength() < b.GetLength();
		return a.CompareNoCase(b) < 0;
	});
	auto& profile = AfxGetProfile();
	const int count = static_cast<int>(std::min<size_t>(expanded.size(), 64));
	profile.WriteInt(IDS_R_SETTINGS, L"MediaBrowserExpandedCount", count);
	for (int i = 0; i < count; ++i) {
		CStringW key;
		key.Format(L"MediaBrowserExpanded%d", i);
		profile.WriteString(IDS_R_SETTINGS, key, expanded[i]);
	}
	const auto selected = m_nodes.find(m_tree.GetSelectedItem());
	const auto first = m_nodes.find(m_tree.GetFirstVisibleItem());
	profile.WriteString(IDS_R_SETTINGS, L"MediaBrowserLastSelection",
		selected == m_nodes.end() ? CStringW() : selected->second.path);
	profile.WriteString(IDS_R_SETTINGS, L"MediaBrowserFirstVisible",
		first == m_nodes.end() ? CStringW() : first->second.path);
}

void CMediaBrowserWnd::CancelRestore()
{
	m_restorePaths.clear();
	m_restoreSelection.Empty();
	m_restoreTop.Empty();
	m_restoreRetried.clear();
}

void CMediaBrowserWnd::ContinueRestore()
{
	if (!IsDrawerVisible() || m_motionActive || m_menuActive || m_labelEditing || m_fileOperationActive) return;
	while (!m_restorePaths.empty()) {
		bool waiting = false;
		const auto item = FindOrLoadPath(m_restorePaths.front(), m_restoreRetried, waiting);
		if (waiting) return;
		if (item && m_nodes.at(item).kind != NodeKind::Video) m_tree.Expand(item, TVE_EXPAND);
		m_restorePaths.pop_front();
		m_restoreRetried.clear();
	}
	if (AfxGetAppSettings().bMediaBrowserFollowPlayback && !m_currentPath.IsEmpty()) {
		m_restoreSelection.Empty();
		m_restoreTop.Empty();
	}
	if (!m_restoreSelection.IsEmpty()) {
		bool waiting = false;
		const auto item = FindOrLoadPath(m_restoreSelection, m_restoreRetried, waiting);
		if (waiting) return;
		if (item) { m_tree.SelectItem(item); m_tree.EnsureVisible(item); }
		m_restoreSelection.Empty();
		m_restoreRetried.clear();
	}
	if (!m_restoreTop.IsEmpty()) {
		bool waiting = false;
		const auto item = FindOrLoadPath(m_restoreTop, m_restoreRetried, waiting);
		if (waiting) return;
		if (item) m_tree.Select(item, TVGN_FIRSTVISIBLE);
		m_restoreTop.Empty();
		m_restoreRetried.clear();
	}
}

void CMediaBrowserWnd::RefreshHistory()
{
	const auto& s = AfxGetAppSettings();
	if (!s.bKeepHistory) {
		m_historyPositions.clear();
		m_historyTick = 0;
		return;
	}
	const ULONGLONG now = GetTickCount64();
	if (m_historyTick && now - m_historyTick < 5000) return;
	m_historyTick = now;
	std::vector<SessionInfo> history;
	AfxGetMyApp()->m_HistoryFile.GetRecentSessions(history, s.nHistoryEntriesMax);
	m_historyPositions.clear();
	for (const auto& entry : history) {
		if (entry.Position <= 0) continue;
		CStringW path = NormalizeBrowserPath(entry.Path);
		path.MakeLower();
		m_historyPositions.emplace(path.GetString(), entry.Position);
	}
	m_tree.Invalidate(FALSE);
}

void CMediaBrowserWnd::UpdateWatch()
{
	if (!IsDrawerVisible() || m_motionActive) return;
	std::vector<CMediaBrowserWatch::Directory> directories;
	std::set<uint64_t> included;
	auto row = m_tree.GetFirstVisibleItem();
	for (unsigned i = 0; row && i <= m_tree.GetVisibleCount() && directories.size() < 16;
			++i, row = m_tree.GetNextVisibleItem(row)) {
		for (auto parent = row; parent && directories.size() < 16; parent = m_tree.GetParentItem(parent)) {
			const auto it = m_nodes.find(parent);
			if (it == m_nodes.end() || it->second.kind == NodeKind::Video
					|| !(m_tree.GetItemState(parent, TVIS_EXPANDED) & TVIS_EXPANDED)) continue;
			if (included.insert(it->second.id).second)
				directories.emplace_back(it->second.id, it->second.path.GetString());
		}
	}
	std::sort(directories.begin(), directories.end());
	m_watch.SetDirectories(std::move(directories));
}

LRESULT CMediaBrowserWnd::OnWatchReady(WPARAM, LPARAM)
{
	const auto changed = m_watch.TakeChanges();
	m_watchDirty.insert(changed.begin(), changed.end());
	if (IsDrawerVisible() && !m_motionActive && !m_watchDirty.empty())
		SetTimer(TIMER_WATCH_REFRESH, 350, nullptr);
	return 0;
}

void CMediaBrowserWnd::ApplyWatchChanges()
{
	KillTimer(TIMER_WATCH_REFRESH);
	if (!IsDrawerVisible() || m_motionActive) return;
	if (!m_menuActive && !m_labelEditing && !m_fileOperationActive) {
		for (auto it = m_watchDirty.begin(); it != m_watchDirty.end();) {
			const auto item = ItemById(*it);
			auto node = m_nodes.find(item);
			if (node == m_nodes.end()) { it = m_watchDirty.erase(it); continue; }
			if (node->second.state == LoadState::Loading) { ++it; continue; }
			node->second.lastScan = 0;
			QueueScan(item, true);
			it = m_watchDirty.erase(it);
		}
	}
	if (!m_watchDirty.empty()) SetTimer(TIMER_WATCH_REFRESH, 350, nullptr);
}

void CMediaBrowserWnd::OnContextMenu(CWnd*, CPoint point)
{
	if (m_fileOperationActive) return;
	const std::weak_ptr<int> session = m_windowSession;
	HTREEITEM item = m_tree.GetSelectedItem();
	if (point.x == -1 && point.y == -1) {
		::GetCursorPos(&point);
	} else {
		CPoint local(point);
		m_tree.ScreenToClient(&local);
		UINT flags = 0;
		item = m_tree.HitTest(local, &flags);
		if (item && (flags & TVHT_ONITEM)) m_tree.SelectItem(item);
		else item = nullptr;
	}
	const auto it = m_nodes.find(item);
	const bool root = it != m_nodes.end() && it->second.kind == NodeKind::Root;
	const bool video = it != m_nodes.end() && it->second.kind == NodeKind::Video;
	const bool node = it != m_nodes.end();
	const auto path = node ? it->second.path : CStringW();
	CMenu menu;
	if (!menu.CreatePopupMenu()) return;
	if (video) {
		menu.AppendMenuW(MF_STRING, 10, L"播放此文件");
		menu.AppendMenuW(MF_STRING, 11, L"从此处连续播放");
		menu.AppendMenuW(MF_STRING, 12, L"播放整个文件夹");
		menu.AppendMenuW(MF_STRING, 13, L"接下来播放");
		menu.AppendMenuW(MF_STRING, 14, L"添加到播放列表");
		menu.AppendMenuW(MF_SEPARATOR);
	} else if (node) {
		menu.AppendMenuW(MF_STRING, 12, L"播放整个文件夹");
		menu.AppendMenuW(MF_STRING, 14, L"添加到播放列表");
		menu.AppendMenuW(MF_SEPARATOR);
	}
	menu.AppendMenuW(MF_STRING, 1, L"添加媒体文件夹…");
	menu.AppendMenuW(MF_STRING, 2, L"刷新当前目录（F5）");
	menu.AppendMenuW(MF_STRING, 3, L"刷新可见目录");
	menu.AppendMenuW(MF_STRING | (m_currentPath.IsEmpty() ? MF_GRAYED : 0), 4, L"定位当前播放文件");
	menu.AppendMenuW(MF_STRING | (AfxGetAppSettings().bMediaBrowserPlaySiblings ? MF_CHECKED : 0), 5, L"双击时连续播放同目录视频");
	if (root) {
		menu.AppendMenuW(MF_SEPARATOR);
		menu.AppendMenuW(MF_STRING, 6, L"修改显示名称");
		menu.AppendMenuW(MF_STRING, 7, L"上移根目录");
		menu.AppendMenuW(MF_STRING, 8, L"下移根目录");
		menu.AppendMenuW(MF_STRING, 9, L"移除根目录入口");
	}
	if (node) menu.AppendMenuW(MF_STRING, 15, L"在资源管理器中打开");
	if (video) {
		menu.AppendMenuW(MF_SEPARATOR);
		menu.AppendMenuW(MF_STRING, 16, L"重命名文件（F2）");
		menu.AppendMenuW(MF_STRING, 17, L"移入回收站（Delete）");
		menu.AppendMenuW(MF_STRING, 18, L"移入回收站并播放下一项");
	}
	CMenu options;
	options.CreatePopupMenu();
	const auto& settings = AfxGetAppSettings();
	options.AppendMenuW(MF_STRING | (settings.bMediaBrowserFollowPlayback ? MF_CHECKED : 0), 19, L"自动跟随当前播放文件");
	options.AppendMenuW(MF_STRING | (settings.bMediaBrowserAnimate ? MF_CHECKED : 0), 20, L"滑动动画");
	options.AppendMenuW(MF_STRING | (settings.bMediaBrowserHover ? MF_CHECKED : 0), 21, L"鼠标触边自动展开");
	options.AppendMenuW(MF_STRING | (m_bPinned ? MF_CHECKED : 0), 22, L"固定抽屉");
	options.AppendMenuW(MF_STRING | (settings.bMediaBrowserRenameSubtitles ? MF_CHECKED : 0), 23, L"同步重命名关联字幕");
	menu.AppendMenuW(MF_POPUP, reinterpret_cast<UINT_PTR>(options.Detach()), L"浏览器设置");
	m_menuActive = true;
	m_pMainFrame->SetColorMenu(menu);
	const UINT cmd = menu.TrackPopupMenu(TPM_LEFTBUTTON | TPM_RETURNCMD, point.x, point.y, this);
	if (session.expired()) return;
	m_menuActive = false;
	switch (cmd) {
		case 1: BrowseForRoot(); break;
		case 2: RefreshTree(); break;
		case 3: RefreshTree(true); break;
		case 4: LocateCurrent(); break;
		case 5: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserPlaySiblings = !s.bMediaBrowserPlaySiblings;
			s.SaveMediaBrowserRoots();
			break;
		}
		case 6: if (root) m_tree.EditLabel(item); break;
		case 7: if (root) MoveRoot(item, -1); break;
		case 8: if (root) MoveRoot(item, 1); break;
		case 9: if (root) RemoveRoot(item); break;
		case 10: PlayNode(item, PlayMode::Single); break;
		case 11: PlayNode(item, PlayMode::FromHere); break;
		case 12: PlayNode(item, PlayMode::Folder); break;
		case 13: PlayNode(item, PlayMode::Next); break;
		case 14: PlayNode(item, PlayMode::Append); break;
		case 16: if (video) m_tree.EditLabel(item); break;
		case 17: if (video) DeleteVideo(item, false); break;
		case 18: if (video) DeleteVideo(item, true); break;
		case 19: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserFollowPlayback = !s.bMediaBrowserFollowPlayback;
			if (!s.bMediaBrowserFollowPlayback) m_locatePending = false;
			else LocateCurrent();
			s.SaveMediaBrowserRoots();
			break;
		}
		case 20: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserAnimate = !s.bMediaBrowserAnimate;
			s.SaveMediaBrowserRoots();
			break;
		}
		case 21: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserHover = !s.bMediaBrowserHover;
			s.SaveMediaBrowserRoots();
			break;
		}
		case 23: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserRenameSubtitles = !s.bMediaBrowserRenameSubtitles;
			s.SaveMediaBrowserRoots();
			break;
		}
		case 22:
			m_bPinned = !m_bPinned;
			AfxGetAppSettings().bMediaBrowserPinned = m_bPinned;
			AfxGetProfile().WriteBool(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_PINNED, m_bPinned);
			Invalidate(FALSE);
			break;
		case 15:
			if (video) {
				const CStringW args = L"/select,\"" + path + L"\"";
				::ShellExecuteW(m_hWnd, L"open", L"explorer.exe", args, nullptr, SW_SHOWNORMAL);
			} else if (node) {
				::ShellExecuteW(m_hWnd, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);
			}
			break;
	}
	if (session.expired()) return;
	if (m_highlightDirty && !m_labelEditing && !m_motionActive && IsDrawerVisible()) UpdateHighlight();
	if (m_locatePending && !m_labelEditing) ContinueLocate();
	ScheduleTreeUpdate();
	RecheckAutoHide();
}

void CMediaBrowserWnd::InitTreeIcons()
{
	// Use generic file-type icons, not per-file shell or thumbnail probing.
	SHFILEINFOW folder{}, video{};
	const UINT flags = SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES;
	::SHGetFileInfoW(L"Folder", FILE_ATTRIBUTE_DIRECTORY, &folder, sizeof(folder), flags);
	::SHGetFileInfoW(L"Video.mkv", FILE_ATTRIBUTE_NORMAL, &video, sizeof(video), flags);
	if (folder.hIcon && video.hIcon && m_icons.Create(
			::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON), ILC_COLOR32 | ILC_MASK, 2, 1)) {
		if (m_icons.Add(folder.hIcon) == 0 && m_icons.Add(video.hIcon) == 1)
			m_tree.SetImageList(&m_icons, TVSIL_NORMAL);
		else m_icons.DeleteImageList();
	}
	if (folder.hIcon) ::DestroyIcon(folder.hIcon);
	if (video.hIcon) ::DestroyIcon(video.hIcon);
}

void CMediaBrowserWnd::OnTreeCustomDraw(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* draw = reinterpret_cast<NMTVCUSTOMDRAW*>(pNMHDR);
	*pResult = CDRF_DODEFAULT;
	if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
		*pResult = CDRF_NOTIFYITEMDRAW;
	} else if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && !(draw->nmcd.uItemState & CDIS_SELECTED)) {
		const auto item = reinterpret_cast<HTREEITEM>(draw->nmcd.dwItemSpec);
		if (m_highlighted.count(item)) draw->clrText = AfxGetAppSettings().bUseDarkTheme ? ThemeRGB(118, 192, 239) : RGB(0, 94, 153);
		else {
			const auto node = m_nodes.find(item);
			if (node != m_nodes.end() && node->second.kind == NodeKind::Video) {
				CStringW key = node->second.path;
				key.MakeLower();
				if (m_historyPositions.count(key.GetString()))
					draw->clrText = AfxGetAppSettings().bUseDarkTheme ? ThemeRGB(130, 166, 144) : RGB(60, 115, 74);
			}
		}
	}
}

HBRUSH CMediaBrowserWnd::OnCtlColor(CDC* dc, CWnd* wnd, UINT type)
{
	if (wnd && (wnd->GetSafeHwnd() == m_search.GetSafeHwnd() || wnd->GetSafeHwnd() == m_searchResults.GetSafeHwnd())
			&& AfxGetAppSettings().bUseDarkTheme && m_searchBrush.GetSafeHandle()) {
		dc->SetTextColor(ThemeRGB(200, 205, 210));
		dc->SetBkColor(ThemeRGB(28, 34, 40));
		return reinterpret_cast<HBRUSH>(m_searchBrush.GetSafeHandle());
	}
	return CWnd::OnCtlColor(dc, wnd, type);
}

void CMediaBrowserWnd::OnSearchChange()
{
	if (!::IsWindow(m_search.m_hWnd) || !::IsWindow(m_searchResults.m_hWnd)) return;
	CStringW query;
	m_search.GetWindowTextW(query);
	query.Trim();
	m_filterActive = !query.IsEmpty();
	m_tree.ShowWindow(m_filterActive ? SW_HIDE : SW_SHOWNA);
	m_searchResults.ShowWindow(m_filterActive ? SW_SHOWNA : SW_HIDE);
	m_searchDirty = m_filterActive;
	m_searchResults.ResetContent();
	m_searchIds.clear();
	KillTimer(TIMER_FILTER);
	if (!m_filterActive) {
		m_searchResults.ResetContent();
		m_searchIds.clear();
	} else ScheduleFilter();
}

void CMediaBrowserWnd::ScheduleFilter()
{
	if (m_filterActive && m_searchDirty && IsDrawerVisible() && !m_motionActive)
		SetTimer(TIMER_FILTER, 120, nullptr);
}

void CMediaBrowserWnd::ApplyFilter()
{
	KillTimer(TIMER_FILTER);
	if (!m_filterActive || !IsDrawerVisible() || m_motionActive) return;
	CStringW query;
	m_search.GetWindowTextW(query);
	query.Trim().MakeLower();
	std::vector<std::pair<CStringW, uint64_t>> matches;
	std::set<std::wstring> seen;
	for (const auto& pair : m_nodes) {
		const auto& node = pair.second;
		if (node.kind != NodeKind::Video) continue;
		CStringW key = node.path;
		key.MakeLower();
		if (key.Find(query) < 0 || !seen.emplace(key.GetString()).second) continue;
		CStringW label = node.path.Mid(node.path.ReverseFind(L'\\') + 1);
		label += L"  —  " + node.path.Left(node.path.ReverseFind(L'\\'));
		matches.emplace_back(std::move(label), node.id);
	}
	std::sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
		const int order = ::StrCmpLogicalW(a.first, b.first);
		return order ? order < 0 : a.second < b.second;
	});
	const int oldSelection = m_searchResults.GetCurSel();
	const uint64_t selectedId = oldSelection >= 0 && static_cast<size_t>(oldSelection) < m_searchIds.size() ? m_searchIds[oldSelection] : 0;
	m_searchResults.SetRedraw(FALSE);
	m_searchResults.ResetContent();
	m_searchIds.clear();
	// Keep the native list responsive for broad queries; users can refine.
	const size_t count = std::min<size_t>(matches.size(), 1000);
	for (size_t i = 0; i < count; ++i) {
		if (m_searchResults.AddString(matches[i].first) >= 0) m_searchIds.push_back(matches[i].second);
	}
	if (matches.size() > count) m_searchResults.AddString(L"结果超过 1000 项，请缩小筛选范围");
	if (matches.empty()) m_searchResults.AddString(L"未找到匹配的已加载视频");
	if (!m_searchIds.empty()) {
		const auto selected = std::find(m_searchIds.begin(), m_searchIds.end(), selectedId);
		if (selected != m_searchIds.end()) m_searchResults.SetCurSel(static_cast<int>(std::distance(m_searchIds.begin(), selected)));
		else if (!selectedId) m_searchResults.SetCurSel(0);
	}
	m_searchResults.SetRedraw(TRUE);
	m_searchResults.Invalidate(FALSE);
	m_searchDirty = false;
}

void CMediaBrowserWnd::OnSearchPlay()
{
	if (m_fileOperationActive) return;
	if (m_searchDirty) ApplyFilter();
	const int selected = m_searchResults.GetCurSel();
	if (selected < 0 || static_cast<size_t>(selected) >= m_searchIds.size()) return;
	const auto item = ItemById(m_searchIds[selected]);
	if (item) PlayNode(item, AfxGetAppSettings().bMediaBrowserPlaySiblings ? PlayMode::Siblings : PlayMode::Single);
}

void CMediaBrowserWnd::ScaleFonts()
{
	NONCLIENTMETRICSW ncm = { sizeof(NONCLIENTMETRICSW) };
	VERIFY(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, ncm.cbSize, &ncm, 0));
	ncm.lfMessageFont.lfHeight = m_pMainFrame->ScaleSystemToMonitorY(ncm.lfMessageFont.lfHeight);

	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetFont(CFont::FromHandle((HFONT)::GetStockObject(DEFAULT_GUI_FONT)), FALSE);
	}
	if (::IsWindow(m_search.m_hWnd)) m_search.SetFont(CFont::FromHandle((HFONT)::GetStockObject(DEFAULT_GUI_FONT)), FALSE);
	if (::IsWindow(m_searchResults.m_hWnd)) m_searchResults.SetFont(CFont::FromHandle((HFONT)::GetStockObject(DEFAULT_GUI_FONT)), FALSE);
	m_font.DeleteObject();
	VERIFY(m_font.CreateFontIndirectW(&ncm.lfMessageFont));
	if (::IsWindow(m_tree.m_hWnd)) {
		m_tree.SetFont(&m_font);
		m_tree.SetItemHeight(m_pMainFrame->ScaleY(24));
	}
	if (::IsWindow(m_search.m_hWnd)) m_search.SetFont(&m_font);
	if (::IsWindow(m_searchResults.m_hWnd)) m_searchResults.SetFont(&m_font);
}

// theme

void CMediaBrowserWnd::ApplyTheme()
{
	const CAppSettings& s = AfxGetAppSettings();
	m_searchBrush.DeleteObject();
	m_searchBrush.CreateSolidBrush(ThemeRGB(28, 34, 40));
	if (::IsWindow(m_search.m_hWnd)) VERIFY(SetWindowSubclass(m_search.m_hWnd, TreeSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this)));
	if (::IsWindow(m_searchResults.m_hWnd)) VERIFY(SetWindowSubclass(m_searchResults.m_hWnd, TreeSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this)));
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
	r_Refresh = CRect(r_Pin.left - margin - btn, r_Pin.top, r_Pin.left - margin, r_Pin.bottom);
	r_Locate = CRect(r_Refresh.left - margin - btn, r_Refresh.top, r_Refresh.left - margin, r_Refresh.bottom);
	r_Add = CRect(r_Locate.left - margin - btn, r_Locate.top, r_Locate.left - margin, r_Locate.bottom);
}

void CMediaBrowserWnd::LayoutChildren()
{
	CRect rcClient;
	GetClientRect(&rcClient);
	const int headerH = m_pMainFrame->ScaleY(HEADER_DIP);
	const int handleW = std::min<int>(m_pMainFrame->ScaleX(HANDLE_DIP), rcClient.Width());
	const int searchH = m_pMainFrame->ScaleY(26);
	const int pad = m_pMainFrame->ScaleX(7);
	const int bodyTop = headerH + searchH + m_pMainFrame->ScaleY(8);
	if (::IsWindow(m_search.m_hWnd)) m_search.MoveWindow(handleW + pad, headerH + m_pMainFrame->ScaleY(3),
		std::max(0, rcClient.Width() - handleW - pad * 2), searchH, FALSE);
	const CRect target(handleW, bodyTop, rcClient.right, std::max<int>(bodyTop, rcClient.bottom));
	if (::IsWindow(m_searchResults.m_hWnd)) m_searchResults.MoveWindow(target, FALSE);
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
	const int reveal = std::clamp(static_cast<int>(width * p + 0.5), 1, width);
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
	m_motionVelocity = 0.0;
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
	if (opening && !m_pMainFrame->CanShowMediaBrowser()) return;

	if (m_motionActive) {
		// Reverse at the last presented phase, without jumping to an endpoint.
		StopMotion();
	} else if (opening) {
		UpdatePosition(); // full-size layout once, while hidden
		m_motionRect = OpenRect();
		m_motionPhase = IsDrawerVisible() ? 1.0 : 0.0;
		m_motionVelocity = 0.0;
		m_revealPx = -1;
	} else {
		m_motionRect = OpenRect();
		m_motionPhase = 1.0;
		m_motionVelocity = 0.0;
		m_revealPx = -1;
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
	const double elapsed = std::chrono::duration<double>(now - m_motionTime).count();
	m_motionTime = now;
	const double target = m_motionOpening ? 1.0 : 0.0;
	const double rate = m_motionOpening ? OPEN_RATE : CLOSE_RATE;
	const double offset = m_motionPhase - target;
	const double slope = m_motionVelocity + rate * offset;
	const double decay = std::exp(-rate * elapsed);
	// Analytic integration keeps both position and velocity continuous when reversed.
	m_motionVelocity = (m_motionVelocity - rate * slope * elapsed) * decay;
	const double phase = target + (offset + slope * elapsed) * decay;
	m_motionPhase = std::clamp(phase, 0.0, 1.0);
	if (phase != m_motionPhase) m_motionVelocity = 0.0;
	if (std::abs(m_motionPhase - target) < 0.003 && std::abs(m_motionVelocity) < 0.15) {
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
	if (!AfxGetAppSettings().bMediaBrowserHover || m_fileOperationActive) return;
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
	m_motionPhase = 0.0;
	m_motionVelocity = 0.0;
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
		MbTrace(L"timer SHOW: state=%d expired=%d", (int)m_state, (int)TimerExpired(nIDEvent));
		if (m_state != MBS_PENDING_SHOW || !TimerExpired(nIDEvent)) {
			return;
		}
		KillTimer(TIMER_SHOW);
		m_timerDeadline = 0;

		CPoint pt;
		m_anchorRect = m_pMainFrame->GetVideoViewRect();
		if (!AfxGetAppSettings().bMediaBrowserHover || !GetCursorPos(&pt) || !m_pMainFrame->CanShowMediaBrowser() || ::GetCapture() || !IsInTriggerBand(pt)) {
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
	if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_KEYDOWN) {
		drawer->m_locatePending = false;
		drawer->CancelRestore();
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
	if (pMsg->message == WM_KEYDOWN && IsDrawerVisible()) {
		if (pMsg->wParam == VK_RETURN && (IsSearchInputWindow(pMsg->hwnd) || pMsg->hwnd == m_searchResults.m_hWnd)) {
			OnSearchPlay();
			return TRUE;
		}
		if (pMsg->wParam == VK_ESCAPE && m_filterActive && (IsSearchInputWindow(pMsg->hwnd) || pMsg->hwnd == m_searchResults.m_hWnd)) {
			m_search.SetWindowTextW(L"");
			m_tree.SetFocus();
			return TRUE;
		}
		if (pMsg->wParam == 'F' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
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
	if (m_fileOperationActive) return;
	if (m_manualClosing) return;
	if (r_Close.PtInRect(point)) {
		CloseByUser();
		return;
	}
	if (r_Add.PtInRect(point)) { BrowseForRoot(); return; }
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

void CMediaBrowserWnd::UpdateButtonHover(CPoint point)
{
	const int button = r_Add.PtInRect(point) ? 1 : r_Refresh.PtInRect(point) ? 2 : r_Pin.PtInRect(point) ? 3 : r_Close.PtInRect(point) ? 4 : r_Locate.PtInRect(point) ? 5 : 0;
	if (button != m_hoverButton) {
		m_hoverButton = button;
		CRect header;
		GetClientRect(&header);
		header.bottom = m_pMainFrame->ScaleY(HEADER_DIP);
		InvalidateRect(header, FALSE);
	}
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
	m_hoverButton = 0;
	m_bInteractionLocked = false;
	m_bSuppressAutoShowUntilLeave = false;
	m_bOpenedByShortcut = false;
	m_bRoutingWheel = false;
	m_bDraggingWidth = false;
	m_manualClosing = false;
	m_motionActive = false;
	m_motionOpening = false;
	m_motionPhase = 0.0;
	m_motionVelocity = 0.0;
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

	if (m_hoverButton) {
		const CRect& button = m_hoverButton == 1 ? r_Add : m_hoverButton == 2 ? r_Refresh : m_hoverButton == 3 ? r_Pin : m_hoverButton == 5 ? r_Locate : r_Close;
		dc.FillSolidRect(button, s.bUseDarkTheme ? ThemeRGB(65, 73, 81) : ::GetSysColor(COLOR_3DLIGHT));
	}
	CRect rcTitle = rcHeader;
	rcTitle.left += m_pMainFrame->ScaleX(10);
	rcTitle.right = std::max(rcTitle.left, r_Add.left - m_pMainFrame->ScaleX(4));
	CFont* pOldFont = dc.SelectObject(&m_font);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(s.bUseDarkTheme ? ThemeRGB(200, 205, 210) : ::GetSysColor(COLOR_WINDOWTEXT));
	dc.DrawText(ResStr(IDS_MEDIABROWSER_TITLE), rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	dc.SelectObject(pOldFont);

	// Add, locate, refresh, pin and close glyphs.
	CPen penNormal(PS_SOLID, m_pMainFrame->ScaleY(2), s.bUseDarkTheme ? ThemeRGB(165, 170, 175) : ::GetSysColor(COLOR_WINDOWTEXT));
	CPen* pOldPen = dc.SelectObject(&penNormal);
	{
		const auto center = r_Add.CenterPoint();
		const int n = m_pMainFrame->ScaleX(5);
		dc.MoveTo(center.x - n, center.y); dc.LineTo(center.x + n, center.y);
		dc.MoveTo(center.x, center.y - n); dc.LineTo(center.x, center.y + n);
		const auto l = r_Locate.CenterPoint();
		dc.Ellipse(l.x - n, l.y - n, l.x + n, l.y + n);
		dc.MoveTo(l.x - n - 2, l.y); dc.LineTo(l.x - n + 1, l.y);
		dc.MoveTo(l.x + n - 1, l.y); dc.LineTo(l.x + n + 2, l.y);
		dc.MoveTo(l.x, l.y - n - 2); dc.LineTo(l.x, l.y - n + 1);
		dc.MoveTo(l.x, l.y + n - 1); dc.LineTo(l.x, l.y + n + 2);
		const auto p = r_Refresh.CenterPoint();
		dc.Arc(p.x - n, p.y - n, p.x + n, p.y + n, p.x + n, p.y, p.x, p.y - n);
		dc.MoveTo(p.x, p.y - n - 2); dc.LineTo(p.x, p.y - n + 3); dc.LineTo(p.x + 4, p.y - n + 3);
	}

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
