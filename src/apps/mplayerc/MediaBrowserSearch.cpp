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
	if (matches.size() > count) m_searchResults.AddString(BrowserText(IDS_MB_FILTER_LIMIT));
	if (matches.empty()) m_searchResults.AddString(BrowserText(IDS_MB_FILTER_EMPTY));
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

