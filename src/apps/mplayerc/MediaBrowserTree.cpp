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
#include "MediaBrowserWnd.h"
#include "MediaBrowserPath.h"
#include <Shlwapi.h>
#include <shellapi.h>
#include <commctrl.h>

// Real directory tree: all enumeration happens in MediaBrowserModel.
namespace {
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
	Node node;
	node.id = ++m_nextNode;
	node.path = path;
	node.kind = kind;
	if (kind == NodeKind::Video) node.state = LoadState::Loaded;
	m_nodes.emplace(item, node);
	m_nodeItems.emplace(node.id, item);
	if (kind != NodeKind::Video) {
		SetStatus(item, BrowserText(IDS_MB_EXPAND));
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
		root.first = MediaBrowserPath::Normalize(root.first);
		const auto item = InsertNode(MediaBrowserPath::RootLabel(root.first, root.second), root.first, NodeKind::Root, TVI_ROOT);
		if (item) m_tree.SetItemData(item, i + 1);
	}
	if (roots.empty()) m_hint = m_tree.InsertItem(BrowserText(IDS_MB_ADD_HINT));
}

std::set<std::wstring> CMediaBrowserWnd::VideoExtensions()
{
	std::set<std::wstring> extensions;
	// Snapshot the current video associations on the UI thread.
	for (const auto& format : AfxGetAppSettings().m_Formats) {
		if (format.GetFileType() != TVideo) continue;
		const CStringW exts = format.GetExts();
		int pos = 0;
		while (pos >= 0) {
			CStringW ext = exts.Tokenize(L" ", pos);
			ext.TrimLeft(L'.').MakeLower();
			if (!ext.IsEmpty()) extensions.emplace(ext.GetString());
		}
	}
	extensions.emplace(L"iso"); // native OpenCurPlaylistItem supports ISO
	return extensions;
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
	request.sort = static_cast<CMediaBrowserModel::SortMode>(AfxGetAppSettings().iMediaBrowserSort);
	request.node = node.id;
	request.serial = ++m_nextSerial;
	request.path = node.path.GetString();
	request.videoExtensions = VideoExtensions();
	node.serial = request.serial;
	// Keep populated directories stable during a background refresh.
	const bool showStatus = !background || node.state != LoadState::Loaded;
	node.state = LoadState::Loading;
	if (showStatus) SetStatus(item, BrowserText(IDS_MB_LOADING));
	if (!m_model.Submit(std::move(request))) {
		node.state = LoadState::Failed;
		SetStatus(item, BrowserText(IDS_MB_SCAN_FAILED));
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
	if (!m_treeUpdateArmed && IsDrawerVisible() && (!m_motionActive || m_motionOpening)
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
		if (!m_tree.GetChildItem(item)) SetStatus(item, BrowserText(IDS_MB_EMPTY));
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
	if (!IsDrawerVisible() || (m_motionActive && !m_motionOpening) || m_menuActive || m_labelEditing || m_fileOperationActive) {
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
			error.Format(BrowserText(IDS_MB_ACCESS_ERROR), result.error);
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
			if (!child) child = InsertNode(entry.name.c_str(), MediaBrowserPath::Join(folder, entry.name.c_str()), kind, item, job.after);
			if (child) {
				m_tree.SetItemData(child, static_cast<DWORD_PTR>(job.index));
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
	if (done) {
		// Reorder retained handles as well as newly inserted nodes.
		SetStatus(item, nullptr);
		TVSORTCB sort{};
		sort.hParent = item;
		sort.lpfnCompare = CompareRootRank;
		m_tree.SortChildrenCB(&sort);
	}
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
			position.Format(BrowserText(IDS_MB_RESUME_POS), seconds / 3600, seconds / 60 % 60, seconds % 60);
			info += position;
		}
		wcsncpy_s(tip->pszText, tip->cchTextMax, info.GetString(), _TRUNCATE);
	}
	*pResult = 0;
}

void CMediaBrowserWnd::OnTreeDelete(NMHDR* pNMHDR, LRESULT* pResult)
{
	auto* notification = reinterpret_cast<NMTREEVIEW*>(pNMHDR);
	if (m_hotTreeItem == notification->itemOld.hItem) m_hotTreeItem = nullptr;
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

void CMediaBrowserWnd::BeginBrowseSession()
{
	if (m_openSession || m_fileOperationActive) return;
	m_openSession = true;
	if (m_firstOpen) {
		m_firstOpen = false;
		const auto root = m_tree.GetRootItem();
		if (root && m_nodes.count(root)) m_tree.Expand(root, TVE_EXPAND);
	} else {
		RefreshTree(true, false);
	}
}

void CMediaBrowserWnd::OnDrawerOpened()
{
	if (m_fileOperationActive) return;
	BeginBrowseSession();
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
		// F5 follows the visible surface, not the previous tree selection
		// hidden behind the search results. A stale row must not retarget.
		HTREEITEM selected = nullptr;
		if (m_filterActive) {
			const int index = m_searchResults.GetCurSel();
			if (index >= 0 && static_cast<size_t>(index) < m_searchIds.size())
				selected = ItemById(m_searchIds[index]);
		} else {
			selected = m_tree.GetSelectedItem();
		}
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

void CMediaBrowserWnd::SetSortMode(int sort)
{
	auto& settings = AfxGetAppSettings();
	if (settings.iMediaBrowserSort == sort) return;
	settings.iMediaBrowserSort = sort;
	InvalidateRect(r_Sort, FALSE);
	settings.SaveMediaBrowserRoots();
	m_playIntent.reset();
	m_scanResults.clear();
	m_apply.reset();
	for (auto& pair : m_nodes) {
		auto& node = pair.second;
		if (node.kind == NodeKind::Video) continue;
		m_model.Cancel(node.id);
		node.serial = ++m_nextSerial;
		node.state = LoadState::Unloaded;
		node.lastScan = 0;
	}
	RefreshTree(true);
}

void CMediaBrowserWnd::OnDropFiles(HDROP drop)
{
	struct Guard { HDROP drop; ~Guard() { ::DragFinish(drop); } } guard{drop};
	if (m_fileOperationActive) return;
	const UINT count = ::DragQueryFileW(drop, UINT_MAX, nullptr, 0);
	for (UINT i = 0; i < count; ++i) {
		const CStringW path = GetDragQueryFileName(drop, i);
		const DWORD attributes = ::GetFileAttributesW(MediaBrowserPath::Extended(path));
		if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) AddRootFolder(path);
	}
}

void CMediaBrowserWnd::AddRootFolder(const CStringW& path)
{
	const auto p = MediaBrowserPath::Normalize(path);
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
	const auto item = InsertNode(MediaBrowserPath::RootLabel(p, CStringW()), p, NodeKind::Root, TVI_ROOT);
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
	if (roots.empty()) m_hint = m_tree.InsertItem(BrowserText(IDS_MB_ADD_HINT));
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
			root.second = name;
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

void CMediaBrowserWnd::OnPlaybackChanged(const CStringW& path)
{
	if (!::IsWindow(m_hWnd)) return;
	const std::weak_ptr<int> session = m_windowSession;
	m_host->OnPlaybackChanged(path);
	if (session.expired()) return;
	const CStringW current = MediaBrowserPath::Normalize(path);
	if (current.CompareNoCase(m_currentPath) == 0) return;
	m_currentPath = current;
	m_highlightDirty = true;
	m_locatePending = AfxGetAppSettings().bMediaBrowserFollowPlayback && !m_followSuspended && !current.IsEmpty();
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
	m_tree.Invalidate(FALSE);
	m_searchResults.Invalidate(FALSE);
	InvalidateRect(r_Locate, FALSE);
}

void CMediaBrowserWnd::LocateCurrent()
{
	if (m_filterActive) m_search.SetWindowTextW(L"");
	CancelRestore();
	m_followSuspended = false;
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
		if (it != m_nodes.end() && MediaBrowserPath::Contains(it->second.path, path) && it->second.path.GetLength() > longest) {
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
			if (it != m_nodes.end() && MediaBrowserPath::Contains(it->second.path, path)) {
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
			m_restorePaths.emplace_back(MediaBrowserPath::Normalize(path));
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
	int previousCount = 0;
	profile.ReadInt(IDS_R_SETTINGS, L"MediaBrowserExpandedCount", previousCount, 0, 64);
	const int count = static_cast<int>(std::min<size_t>(expanded.size(), 64));
	profile.WriteInt(IDS_R_SETTINGS, L"MediaBrowserExpandedCount", count);
	for (int i = 0; i < count; ++i) {
		CStringW key;
		key.Format(L"MediaBrowserExpanded%d", i);
		profile.WriteString(IDS_R_SETTINGS, key, expanded[i]);
	}
	for (int i = count; i < previousCount; ++i) {
		CStringW key;
		key.Format(L"MediaBrowserExpanded%d", i);
		profile.DeleteValue(IDS_R_SETTINGS, key);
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
		CStringW path = MediaBrowserPath::Normalize(entry.Path);
		path.MakeLower();
		m_historyPositions.emplace(path.GetString(), entry.Position);
	}
	m_tree.Invalidate(FALSE);
	m_searchResults.Invalidate(FALSE);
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
	m_watch.SetDirectories(std::move(directories), static_cast<CMediaBrowserModel::SortMode>(AfxGetAppSettings().iMediaBrowserSort));
}

LRESULT CMediaBrowserWnd::OnWatchReady(WPARAM, LPARAM)
{
	const auto changed = m_watch.TakeChanges();
	// Coalesce from the first event. Resetting the deadline on every write
	// can indefinitely hide a new episode while another file is growing.
	const bool first = m_watchDirty.empty();
	m_watchDirty.insert(changed.begin(), changed.end());
	if (first && IsDrawerVisible() && !m_motionActive && !m_watchDirty.empty())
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

