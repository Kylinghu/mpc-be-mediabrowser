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

namespace {
	enum : UINT {
		MBC_ADD_ROOT = 0xE101,
		MBC_REFRESH,
		MBC_REFRESH_ALL,
		MBC_LOCATE,
		MBC_SIBLINGS,
		MBC_ROOT_NAME,
		MBC_ROOT_UP,
		MBC_ROOT_DOWN,
		MBC_ROOT_REMOVE,
		MBC_PLAY,
		MBC_PLAY_FROM,
		MBC_PLAY_FOLDER,
		MBC_PLAY_NEXT,
		MBC_APPEND,
		MBC_EXPLORER,
		MBC_RENAME,
		MBC_RECYCLE,
		MBC_RECYCLE_NEXT,
		MBC_FOLLOW,
		MBC_ANIMATE,
		MBC_HOVER,
		MBC_PIN,
		MBC_RENAME_SUBS,
		MBC_SORT_NAME,
		MBC_SORT_MODIFIED,
		MBC_SORT_SIZE,
	};

	HTREEITEM HitBrowserRow(CTreeCtrl& tree, CPoint screen)
	{
		CRect client;
		tree.GetClientRect(&client);
		tree.ScreenToClient(&screen);
		if (!client.PtInRect(screen)) return nullptr;
		UINT flags = 0;
		const auto item = tree.HitTest(screen, &flags);
		return item && (flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))
			&& !(flags & TVHT_ONITEMBUTTON) ? item : nullptr;
	}

	void ShowFileError(HWND owner, const CStringW& path, const MediaBrowserFileOps::Result& result)
	{
		CStringW detail;
		const DWORD code = HRESULT_FACILITY(result.hr) == FACILITY_WIN32 ? HRESULT_CODE(result.hr) : result.hr;
		LPWSTR systemMessage = nullptr;
		if (::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
				nullptr, code, 0, reinterpret_cast<LPWSTR>(&systemMessage), 0, nullptr)) {
			detail = systemMessage;
			::LocalFree(systemMessage);
			detail.Trim();
		} else detail.Format(L"0x%08lX", static_cast<unsigned long>(result.hr));
		CStringW error = BrowserText(IDS_MB_FILE_FAILED) + detail + L"\n\n" + path;
		if (result.rollbackIncomplete) error += BrowserText(IDS_MB_ROLLBACK);
		::MessageBoxW(owner, error, BrowserText(IDS_MEDIABROWSER_TITLE), MB_OK | MB_ICONERROR);
	}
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
	it->second.lastScan = 0;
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
	std::vector<HTREEITEM> parents;
	const auto folder = MediaBrowserPath::Normalize(oldPath.Left(oldPath.ReverseFind(L'\\') + 1));
	for (const auto& pair : m_nodes) {
		const auto& node = pair.second;
		if (node.kind == NodeKind::Video) {
			if (node.path.CompareNoCase(oldPath) == 0) removed.push_back(pair.first);
		} else if (node.path.CompareNoCase(folder) == 0) {
			// An overlapping root may still have a pending result containing
			// this file, even when its row has not yet been inserted.
			parents.push_back(pair.first);
		}
	}
	// Invalidate before deleting handles that an incremental scan may have
	// indexed. Never let a pre-operation result resurrect the old file.
	for (auto parent : parents) InvalidateFolder(parent);
	if (!newPath.IsEmpty()) m_selectAfterRefresh = newPath;
	for (auto item : removed) if (m_nodes.count(item)) m_tree.DeleteItem(item);
	ScheduleFilter();
}

void CMediaBrowserWnd::ReopenBrowserFile(const CStringW& path, REFERENCE_TIME position, const MediaBrowserPlaybackSnapshot* snapshot)
{
	m_host->ReopenFile(path, position, snapshot);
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
		::MessageBoxW(m_host->GetSafeHwnd(), BrowserText(IDS_MB_INVALID_NAME), BrowserText(IDS_MEDIABROWSER_TITLE), MB_OK | MB_ICONINFORMATION);
		return;
	}
	auto* frame = m_host.get();
	if (frame->IsMediaBusy()) {
		::MessageBoxW(frame->GetSafeHwnd(), BrowserText(IDS_MB_PLAYER_BUSY), BrowserText(IDS_MEDIABROWSER_TITLE), MB_OK | MB_ICONINFORMATION);
		return;
	}
	const std::weak_ptr<int> session = m_windowSession;
	m_fileOperationActive = true;
	StopTreeUpdate();
	m_playIntent.reset();
	if (deleting) {
		CStringW message = BrowserText(IDS_MB_RECYCLE_PROMPT) + path;
		if (playNext) message += BrowserText(IDS_MB_NEXT_PROMPT);
		const auto answer = ::MessageBoxW(frame->GetSafeHwnd(), message, BrowserText(IDS_MEDIABROWSER_TITLE), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
		if (session.expired()) return;
		if (answer != IDYES) {
			EndFileChange();
			return;
		}
	}
	// The confirmation dialog pumps messages. Do not redirect an old
	// command to the current selection or a recycled tree handle.
	if (!::IsWindow(m_hWnd) || ItemById(id) != item) {
		EndFileChange();
		return;
	}
	if (frame->IsMediaBusy()) {
		::MessageBoxW(frame->GetSafeHwnd(), BrowserText(IDS_MB_PLAYER_BUSY), BrowserText(IDS_MEDIABROWSER_TITLE), MB_OK | MB_ICONINFORMATION);
		if (!session.expired()) EndFileChange();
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
	if (frame->IsMediaLoaded()) {
		playing = MediaBrowserPath::Normalize(frame->GetCurrentMediaPath());
	}
	const bool current = !playing.IsEmpty() && playing.CompareNoCase(path) == 0;
	const auto playback = current ? frame->CapturePlayback() : MediaBrowserPlaybackSnapshot{};
	if (current) frame->CloseMedia();
	if (session.expired()) return;
	if (current && !frame->IsMediaClosed()) {
		EndFileChange();
		return;
	}

	auto change = std::make_unique<FileChange>();
	change->path = path;
	change->sibling = sibling;
	change->current = current;
	change->playback = playback;
	change->deleting = deleting;
	change->playNext = playNext;
	change->playbackGeneration = m_playbackGeneration;
	m_fileChange = std::move(change);
	if (!m_fileWorker.Submit(frame->GetSafeHwnd(), path, newName, AfxGetAppSettings().bMediaBrowserRenameSubtitles, VideoExtensions())) {
		m_fileChange.reset();
		if (current && !m_closeAfterFileOperation) ReopenBrowserFile(path, playback.position, &playback);
		if (!session.expired()) ShowFileError(frame->GetSafeHwnd(), path, {HRESULT_FROM_WIN32(ERROR_NOT_READY)});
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
	if (m_closeAfterFileOperation) {
		m_closeAfterFileOperation = false;
		::PostMessageW(m_host->GetSafeHwnd(), WM_CLOSE, 0, 0);
		return;
	}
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
	auto* frame = m_host.get();
	const bool restore = !m_closeAfterFileOperation && change->current && change->playbackGeneration == m_playbackGeneration
		&& frame->IsMediaClosed();
	if (!result.ok()) {
		if (restore) ReopenBrowserFile(change->path, change->playback.position, &change->playback);
		if (session.expired()) return;
		if (!result.cancelled) ShowFileError(frame->GetSafeHwnd(), change->path, result);
		if (!session.expired()) EndFileChange();
		return;
	}
	const CStringW destination = completion->destination;
	const CStringW successor = frame->ApplyFileChange(
		change->path, destination, restore && change->playNext, completion->renamedSubtitles);
	UpdateFileNodes(change->path, destination);
	if (restore) {
		if (!change->deleting) ReopenBrowserFile(destination, change->playback.position, &change->playback);
		else if (change->playNext) ReopenBrowserFile(successor.IsEmpty() ? change->sibling : successor, INVALID_TIME);
	}
	if (!session.expired()) EndFileChange();
}

void CMediaBrowserWnd::QueuePlayback(const std::vector<CStringW>& files, PlayMode mode, const CStringW& start)
{
	if (files.empty() || m_fileOperationActive) return;
	const bool replace = mode != PlayMode::Next && mode != PlayMode::Append;
	m_host->QueueFiles(files, replace, mode == PlayMode::Next, start);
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
		const auto path = MediaBrowserPath::Join(it->second.path, entry.name.c_str());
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
	if (mode != PlayMode::Next && mode != PlayMode::Append) m_followSuspended = false;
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
	const auto item = HitBrowserRow(m_tree, point);
	if (!item) return;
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

void CMediaBrowserWnd::OnContextMenu(CWnd* source, CPoint point)
{
	if (m_fileOperationActive || m_menuActive || m_labelEditing) return;
	const std::weak_ptr<int> session = m_windowSession;
	const bool keyboard = point.x == -1 && point.y == -1;
	const bool search = m_filterActive;
	HTREEITEM item = nullptr;
	CRect row;
	if (search) {
		// The results list covers the tree. Never use the hidden tree's
		// selection or hit-test a mouse coordinate against both controls.
		int index = LB_ERR;
		if (keyboard) {
			if (source == &m_searchResults || ::GetFocus() == m_searchResults.m_hWnd)
				index = m_searchResults.GetCurSel();
		} else {
			CPoint local(point);
			m_searchResults.ScreenToClient(&local);
			BOOL outside = FALSE;
			index = m_searchResults.ItemFromPoint(local, outside);
			if (outside || m_searchResults.GetItemRect(index, &row) == LB_ERR || !row.PtInRect(local))
				index = LB_ERR;
		}
		if (index >= 0 && static_cast<size_t>(index) < m_searchIds.size()) {
			item = ItemById(m_searchIds[index]);
			if (item) {
				m_searchResults.SetCurSel(index);
				if (keyboard && m_searchResults.GetItemRect(index, &row) != LB_ERR) {
					point = row.CenterPoint();
					m_searchResults.ClientToScreen(&point);
				}
			}
		}
	} else if (keyboard) {
		if (source == &m_tree || ::GetFocus() == m_tree.m_hWnd) item = m_tree.GetSelectedItem();
		if (item && m_tree.GetItemRect(item, &row, FALSE)) {
			point = row.CenterPoint();
			m_tree.ClientToScreen(&point);
		}
	} else {
		item = HitBrowserRow(m_tree, point);
		if (item) m_tree.SelectItem(item);
	}
	if (keyboard && point.x == -1 && point.y == -1) ::GetCursorPos(&point);
	const auto it = m_nodes.find(item);
	const bool root = it != m_nodes.end() && it->second.kind == NodeKind::Root;
	const bool video = it != m_nodes.end() && it->second.kind == NodeKind::Video;
	const bool node = it != m_nodes.end();
	const auto path = node ? it->second.path : CStringW();
	const uint64_t targetId = node ? it->second.id : 0;
	CMenu menu;
	if (!menu.CreatePopupMenu()) return;
	if (video) {
		// Do not build the browser settings or sort menus for every file.
		// Folder and background clicks still expose all browser commands.
		CMenu playlist;
		if (!playlist.CreatePopupMenu()) return;
		playlist.AppendMenuW(MF_STRING, MBC_PLAY_NEXT, BrowserText(IDS_MB_PLAY_NEXT));
		playlist.AppendMenuW(MF_STRING, MBC_APPEND, BrowserText(IDS_MB_APPEND));
		playlist.AppendMenuW(MF_SEPARATOR);
		playlist.AppendMenuW(MF_STRING, MBC_PLAY_FROM, BrowserText(IDS_MB_PLAY_FROM));
		playlist.AppendMenuW(MF_STRING, MBC_PLAY_FOLDER, BrowserText(IDS_MB_PLAY_FOLDER));
		menu.AppendMenuW(MF_STRING, MBC_PLAY, BrowserText(IDS_MB_PLAY));
		if (!menu.AppendMenuW(MF_POPUP, reinterpret_cast<UINT_PTR>(playlist.m_hMenu), BrowserText(IDS_PLAYLIST_CAPTION))) return;
		playlist.Detach(); // ownership transferred to menu
		menu.AppendMenuW(MF_SEPARATOR);
		menu.AppendMenuW(MF_STRING, MBC_EXPLORER, BrowserText(IDS_MB_EXPLORER));
		if (!search) menu.AppendMenuW(MF_STRING, MBC_RENAME, BrowserText(IDS_MB_RENAME));
		menu.AppendMenuW(MF_STRING, MBC_RECYCLE, BrowserText(IDS_MB_RECYCLE));
		if (path.CompareNoCase(m_currentPath) == 0)
			menu.AppendMenuW(MF_STRING, MBC_RECYCLE_NEXT, BrowserText(IDS_MB_RECYCLE_NEXT));
	} else {
		if (node) {
			menu.AppendMenuW(MF_STRING, MBC_PLAY_FOLDER, BrowserText(IDS_MB_PLAY_FOLDER));
			menu.AppendMenuW(MF_STRING, MBC_APPEND, BrowserText(IDS_MB_APPEND));
			menu.AppendMenuW(MF_SEPARATOR);
		}
		menu.AppendMenuW(MF_STRING, MBC_ADD_ROOT, BrowserText(IDS_MB_ADD_ROOT));
		menu.AppendMenuW(MF_STRING, MBC_REFRESH, BrowserText(IDS_MB_REFRESH));
		menu.AppendMenuW(MF_STRING, MBC_REFRESH_ALL, BrowserText(IDS_MB_REFRESH_ALL));
		menu.AppendMenuW(MF_STRING | (m_currentPath.IsEmpty() ? MF_GRAYED : 0), MBC_LOCATE, BrowserText(IDS_MB_LOCATE));
		menu.AppendMenuW(MF_STRING | (AfxGetAppSettings().bMediaBrowserPlaySiblings ? MF_CHECKED : 0), MBC_SIBLINGS, BrowserText(IDS_MB_SIBLINGS));
		if (root) {
			menu.AppendMenuW(MF_SEPARATOR);
			menu.AppendMenuW(MF_STRING, MBC_ROOT_NAME, BrowserText(IDS_MB_ROOT_NAME));
			menu.AppendMenuW(MF_STRING, MBC_ROOT_UP, BrowserText(IDS_MB_ROOT_UP));
			menu.AppendMenuW(MF_STRING, MBC_ROOT_DOWN, BrowserText(IDS_MB_ROOT_DOWN));
			menu.AppendMenuW(MF_STRING, MBC_ROOT_REMOVE, BrowserText(IDS_MB_ROOT_REMOVE));
		}
		if (node) menu.AppendMenuW(MF_STRING, MBC_EXPLORER, BrowserText(IDS_MB_EXPLORER));

		CMenu options;
		if (!options.CreatePopupMenu()) return;
		const auto& settings = AfxGetAppSettings();
		options.AppendMenuW(MF_STRING | (settings.bMediaBrowserFollowPlayback ? MF_CHECKED : 0), MBC_FOLLOW, BrowserText(IDS_MB_FOLLOW));
		options.AppendMenuW(MF_STRING | (settings.bMediaBrowserAnimate ? MF_CHECKED : 0), MBC_ANIMATE, BrowserText(IDS_MB_ANIMATE));
		options.AppendMenuW(MF_STRING | (settings.bMediaBrowserHover ? MF_CHECKED : 0), MBC_HOVER, BrowserText(IDS_MB_HOVER));
		options.AppendMenuW(MF_STRING | (m_bPinned ? MF_CHECKED : 0), MBC_PIN, BrowserText(IDS_MB_PIN));
		options.AppendMenuW(MF_STRING | (settings.bMediaBrowserRenameSubtitles ? MF_CHECKED : 0), MBC_RENAME_SUBS, BrowserText(IDS_MB_RENAME_SUBS));
		CMenu sorting;
		if (!sorting.CreatePopupMenu()) return;
		sorting.AppendMenuW(MF_STRING | (settings.iMediaBrowserSort == 0 ? MF_CHECKED : 0), MBC_SORT_NAME, BrowserText(IDS_MB_SORT_NAME));
		sorting.AppendMenuW(MF_STRING | (settings.iMediaBrowserSort == 1 ? MF_CHECKED : 0), MBC_SORT_MODIFIED, BrowserText(IDS_MB_SORT_MODIFIED));
		sorting.AppendMenuW(MF_STRING | (settings.iMediaBrowserSort == 2 ? MF_CHECKED : 0), MBC_SORT_SIZE, BrowserText(IDS_MB_SORT_SIZE));
		menu.AppendMenuW(MF_SEPARATOR);
		if (!menu.AppendMenuW(MF_POPUP, reinterpret_cast<UINT_PTR>(sorting.m_hMenu), BrowserText(IDS_MB_SORT))) return;
		sorting.Detach();
		if (!menu.AppendMenuW(MF_POPUP, reinterpret_cast<UINT_PTR>(options.m_hMenu), BrowserText(IDS_MB_SETTINGS))) return;
		options.Detach();
	}

	// Use MPC-BE's native right-button tracking (MainFrm.cpp). Leave a
	// clear column under the pointer so the next row is not under this
	// popup. Choose the roomy side of the actual monitor, including on
	// desktops with negative screen coordinates.
	UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_NOANIMATION;
	if (!keyboard) {
		flags |= TPM_RIGHTBUTTON;
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		const bool openLeft = !::GetMonitorInfoW(::MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &monitor)
			|| point.x - monitor.rcWork.left >= monitor.rcWork.right - point.x;
		const int gap = m_host->ScaleX(12);
		if (openLeft) flags |= TPM_RIGHTALIGN;
		point.x += openLeft ? -gap : gap;
	}
	m_menuActive = true;
	// The drawer owns this popup. The frame's dark-menu helper switches
	// every item to owner-draw, but only the frame handles menu metrics
	// and painting. Keep native text items, including all submenus.
	UINT cmd = menu.TrackPopupMenu(flags, point.x, point.y, this);
	if (session.expired()) return;
	m_menuActive = false;
	// A modal menu can outlive its original row. Resolve the same node
	// again, never a different file now displayed at the same location.
	if (cmd && node && ItemById(targetId) != item) cmd = 0;
	switch (cmd) {
		case MBC_ADD_ROOT:
			if (m_filterActive) m_search.SetWindowTextW(L"");
			BrowseForRoot();
			break;
		case MBC_REFRESH: RefreshTree(); break;
		case MBC_REFRESH_ALL: RefreshTree(true); break;
		case MBC_LOCATE: LocateCurrent(); break;
		case MBC_SIBLINGS: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserPlaySiblings = !s.bMediaBrowserPlaySiblings;
			s.SaveMediaBrowserRoots();
			break;
		}
		case MBC_ROOT_NAME: if (root) m_tree.EditLabel(item); break;
		case MBC_ROOT_UP: if (root) MoveRoot(item, -1); break;
		case MBC_ROOT_DOWN: if (root) MoveRoot(item, 1); break;
		case MBC_ROOT_REMOVE: if (root) RemoveRoot(item); break;
		case MBC_PLAY: PlayNode(item, PlayMode::Single); break;
		case MBC_PLAY_FROM: PlayNode(item, PlayMode::FromHere); break;
		case MBC_PLAY_FOLDER: PlayNode(item, PlayMode::Folder); break;
		case MBC_PLAY_NEXT: PlayNode(item, PlayMode::Next); break;
		case MBC_APPEND: PlayNode(item, PlayMode::Append); break;
		case MBC_RENAME: if (video) m_tree.EditLabel(item); break;
		case MBC_RECYCLE: if (video) DeleteVideo(item, false); break;
		case MBC_RECYCLE_NEXT: if (video && path.CompareNoCase(m_currentPath) == 0) DeleteVideo(item, true); break;
		case MBC_FOLLOW: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserFollowPlayback = !s.bMediaBrowserFollowPlayback;
			if (!s.bMediaBrowserFollowPlayback) m_locatePending = false;
			else LocateCurrent();
			s.SaveMediaBrowserRoots();
			break;
		}
		case MBC_ANIMATE: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserAnimate = !s.bMediaBrowserAnimate;
			s.SaveMediaBrowserRoots();
			break;
		}
		case MBC_HOVER: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserHover = !s.bMediaBrowserHover;
			s.SaveMediaBrowserRoots();
			break;
		}
		case MBC_SORT_NAME: case MBC_SORT_MODIFIED: case MBC_SORT_SIZE:
			SetSortMode(static_cast<int>(cmd - MBC_SORT_NAME));
			break;
		case MBC_RENAME_SUBS: {
			auto& s = AfxGetAppSettings();
			s.bMediaBrowserRenameSubtitles = !s.bMediaBrowserRenameSubtitles;
			s.SaveMediaBrowserRoots();
			break;
		}
		case MBC_PIN:
			m_bPinned = !m_bPinned;
			AfxGetAppSettings().bMediaBrowserPinned = m_bPinned;
			AfxGetProfile().WriteBool(IDS_R_SETTINGS, IDS_RS_MEDIABROWSER_PINNED, m_bPinned);
			Invalidate(FALSE);
			break;
		case MBC_EXPLORER:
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

