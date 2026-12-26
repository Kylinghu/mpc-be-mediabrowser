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

// Shared renderer: show what can be played first. Times come from the
// existing local history snapshot; drawing must never query the filesystem.
void CMediaBrowserWnd::DrawMediaRow(CDC& dc, CRect row, HTREEITEM item, int textLeft,
	bool selected, bool hot, bool result)
{
	const auto& colors = m_colors;
	const auto node = m_nodes.find(item);
	const bool valid = node != m_nodes.end();
	const bool video = valid && node->second.kind == NodeKind::Video;
	const bool folder = valid && !video;
	const bool playing = video && m_highlighted.count(item) != 0;
	const bool hint = item && item == m_hint;
	const auto x = [&](int d) { return m_host->ScaleX(d); };
	const auto y = [&](int d) { return m_host->ScaleY(d); };
	const int state = dc.SaveDC();
	dc.IntersectClipRect(row);
	dc.FillSolidRect(row, colors.background);
	CRect card = row;
	card.DeflateRect(x(3), y(2));
	const int middle = card.CenterPoint().y;
	const COLORREF fill = playing ? colors.active : selected ? colors.selected : hot || hint ? colors.hover : colors.background;
	const bool focus = selected && ::GetFocus() == (result ? m_searchResults.m_hWnd : m_tree.m_hWnd);
	if (!card.IsRectEmpty() && (playing || selected || hot || hint)) {
		CBrush brush(fill);
		const bool outline = focus || (selected && fill == colors.background);
		CPen edge(PS_SOLID, 1, outline ? colors.accent : fill);
		auto* oldBrush = dc.SelectObject(&brush);
		auto* oldPen = dc.SelectObject(&edge);
		dc.RoundRect(card, CPoint(x(12), y(12)));
		dc.SelectObject(oldPen);
		dc.SelectObject(oldBrush);
	}
	if (playing) dc.FillSolidRect(card.left, middle - y(9), x(3), y(18), colors.accent);
	dc.SetBkMode(TRANSPARENT);
	const UINT style = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
	if (!valid) {
		// A deleted search result can outlive its node until the next filter pass.
		if (!result) {
			auto label = card;
			label.left += x(12);
			label.right -= x(8);
			dc.SelectObject(hint ? &m_strongFont : &m_font);
			dc.SetTextColor(hint ? colors.accent : colors.muted);
			dc.DrawText(m_tree.GetItemText(item), label, style);
		}
		dc.RestoreDC(state);
		return;
	}
	const auto& path = node->second.path;
	const int slash = path.ReverseFind(L'\\');
	CStringW name = result ? path.Mid(slash + 1) : m_tree.GetItemText(item);
	int icon = result ? x(22) : std::max(x(29), textLeft + x(9));
	// Keep deep folder names visible when the drawer is narrow.
	icon = std::min(icon, std::max(x(29), row.Width() - x(125)));
	if (folder) {
		const bool expanded = !!(m_tree.GetItemState(item, TVIS_EXPANDED) & TVIS_EXPANDED);
		DrawGlyph(dc, expanded ? Glyph::Down : Glyph::Right, CPoint(icon - x(17), middle), colors.muted);
	}
	DrawGlyph(dc, playing ? Glyph::Playing : folder ? Glyph::Folder : Glyph::Video,
		CPoint(icon, middle), playing ? colors.accent : folder ? colors.foreground : colors.muted);

	const int left = icon + x(16);
	CRect title(left, row.top, card.right - x(10), row.bottom);
	if (result) {
		title.top += y(5);
		title.bottom = middle + y(1);
		CRect detail(left, title.bottom, title.right, row.bottom - y(5));
		if (slash >= 0 && !detail.IsRectEmpty()) {
			dc.SelectObject(&m_metaFont);
			dc.SetTextColor(colors.muted);
			dc.DrawText(path.Left(slash), detail, DT_SINGLELINE | DT_NOPREFIX | DT_PATH_ELLIPSIS | DT_VCENTER);
		}
	}
	if (video && title.Width() > x(140)) {
		CStringW meta;
		bool resume = false;
		if (!playing) {
			auto key = path;
			key.MakeLower();
			const auto previous = m_historyPositions.find(key.GetString());
			if (previous != m_historyPositions.end()) {
				const auto sec = previous->second / 10000000;
				if (sec >= 3600) meta.Format(L"%lld:%02lld:%02lld", sec / 3600, sec / 60 % 60, sec % 60);
				else meta.Format(L"%02lld:%02lld", sec / 60, sec % 60);
				resume = true;
			}
		}
		const int dot = name.ReverseFind(L'.');
		if (!resume && dot > 0 && name.GetLength() - dot <= 6) {
			meta = name.Mid(dot + 1);
			meta.MakeUpper();
		}
		dc.SelectObject(&m_metaFont);
		const int metaWidth = dc.GetTextExtent(meta).cx;
		const int reserve = metaWidth + x(resume ? 32 : 14);
		if (!meta.IsEmpty() && title.Width() - reserve >= x(84)) {
			CRect right = title;
			right.left = right.right - metaWidth;
			dc.SetTextColor(playing ? colors.accent : colors.muted);
			dc.DrawText(meta, right, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
			if (resume) DrawGlyph(dc, Glyph::Clock, CPoint(right.left - x(12), right.CenterPoint().y), colors.muted);
			else name = name.Left(dot);
			title.right -= reserve;
		}
	}
	if (!title.IsRectEmpty()) {
		dc.SetTextColor(playing ? colors.accent : colors.foreground);
		dc.SelectObject(playing || folder ? &m_strongFont : &m_font);
		dc.DrawText(name, title, style);
	}
	dc.RestoreDC(state);
}

void CMediaBrowserWnd::OnTreeCustomDraw(NMHDR* hdr, LRESULT* answer)
{
	const auto& draw = reinterpret_cast<NMTVCUSTOMDRAW*>(hdr)->nmcd;
	*answer = CDRF_DODEFAULT;
	if (draw.dwDrawStage == CDDS_PREPAINT) {
		*answer = CDRF_NOTIFYITEMDRAW;
	} else if (draw.dwDrawStage == CDDS_ITEMPREPAINT) {
		const auto item = reinterpret_cast<HTREEITEM>(draw.dwItemSpec);
		CRect row, text;
		m_tree.GetClientRect(&row);
		if (!m_tree.GetItemRect(item, text, TRUE)) return;
		row.top = text.top;
		row.bottom = text.bottom;
		const bool selected = m_tree.GetSelectedItem() == item;
		if (selected && m_labelEditing) return; // preserve the native inline editor
		DrawMediaRow(*CDC::FromHandle(draw.hdc), row, item, text.left, selected, m_hotTreeItem == item, false);
		*answer = CDRF_SKIPDEFAULT;
	}
}

void CMediaBrowserWnd::OnMeasureItem(int id, LPMEASUREITEMSTRUCT item)
{
	if (id == 3 && item->CtlType == ODT_LISTBOX) {
		item->itemHeight = m_host->ScaleY(54);
		return;
	}
	CWnd::OnMeasureItem(id, item);
}

void CMediaBrowserWnd::OnDrawItem(int id, LPDRAWITEMSTRUCT item)
{
	if (id != 3 || item->CtlType != ODT_LISTBOX) {
		CWnd::OnDrawItem(id, item);
		return;
	}
	auto& dc = *CDC::FromHandle(item->hDC);
	CRect row(item->rcItem);
	const UINT index = item->itemID;
	if (index < m_searchIds.size()) {
		DrawMediaRow(dc, row, ItemById(m_searchIds[index]), 0, !!(item->itemState & ODS_SELECTED),
			m_hotResult == static_cast<int>(index), true);
	} else {
		dc.FillSolidRect(row, m_colors.background);
		if (index == static_cast<UINT>(-1)) return;
		CStringW notice;
		m_searchResults.GetText(index, notice);
		const int state = dc.SaveDC();
		dc.SelectObject(&m_font);
		dc.SetBkMode(TRANSPARENT);
		dc.SetTextColor(m_colors.muted);
		row.DeflateRect(m_host->ScaleX(12), 0);
		dc.DrawText(notice, row, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.RestoreDC(state);
	}
}

void CMediaBrowserWnd::UpdateRowHover(HWND hwnd, const CPoint* pt)
{
	CRect bounds;
	if (hwnd == m_tree.m_hWnd) {
		const auto hot = pt ? m_tree.HitTest(*pt) : nullptr;
		if (hot == m_hotTreeItem) return;
		if (m_hotTreeItem && m_tree.GetItemRect(m_hotTreeItem, bounds, FALSE)) m_tree.InvalidateRect(bounds, FALSE);
		m_hotTreeItem = hot;
		if (hot && m_tree.GetItemRect(hot, bounds, FALSE)) m_tree.InvalidateRect(bounds, FALSE);
	} else {
		BOOL outside = FALSE;
		int hot = pt ? static_cast<int>(m_searchResults.ItemFromPoint(*pt, outside)) : -1;
		if (!pt || outside || hot < 0 || m_searchResults.GetItemRect(hot, bounds) == LB_ERR || !bounds.PtInRect(*pt)) hot = -1;
		if (hot == m_hotResult) return;
		if (m_hotResult >= 0 && m_searchResults.GetItemRect(m_hotResult, bounds) != LB_ERR) m_searchResults.InvalidateRect(bounds, FALSE);
		m_hotResult = hot;
		if (hot >= 0 && m_searchResults.GetItemRect(hot, bounds) != LB_ERR) m_searchResults.InvalidateRect(bounds, FALSE);
	}
}

HBRUSH CMediaBrowserWnd::OnCtlColor(CDC* dc, CWnd* wnd, UINT type)
{
	if (wnd && m_searchBrush.GetSafeHandle() && m_bodyBrush.GetSafeHandle()) {
		const bool edit = wnd->m_hWnd == m_search.m_hWnd;
		if (edit || wnd->m_hWnd == m_searchResults.m_hWnd) {
			dc->SetTextColor(m_colors.foreground);
			dc->SetBkColor(edit ? m_colors.field : m_colors.background);
			return reinterpret_cast<HBRUSH>(edit ? m_searchBrush.GetSafeHandle() : m_bodyBrush.GetSafeHandle());
		}
	}
	return CWnd::OnCtlColor(dc, wnd, type);
}

void CMediaBrowserWnd::OnSearchChange()
{
	if (!::IsWindow(m_search.m_hWnd) || !::IsWindow(m_searchResults.m_hWnd)) return;
	CStringW query;
	m_search.GetWindowTextW(query);
	query.Trim();
	const bool prevFilter = m_filterActive;
	m_filterActive = !query.IsEmpty();
	m_hotTreeItem = nullptr;
	m_hotResult = -1;
	if (prevFilter != m_filterActive) {
		CalcTopBarRects();
		LayoutChildren();
	}
	m_tree.ShowWindow(m_filterActive ? SW_HIDE : SW_SHOWNA);
	m_searchResults.ShowWindow(m_filterActive ? SW_SHOWNA : SW_HIDE);
	m_searchDirty = m_filterActive;
	m_searchResults.ResetContent();
	m_searchIds.clear();
	KillTimer(TIMER_FILTER);
	if (m_filterActive) ScheduleFilter();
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
	m_hotResult = -1;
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

