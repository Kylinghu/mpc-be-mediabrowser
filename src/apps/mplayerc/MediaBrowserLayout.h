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

#pragma once

// Screen-pixel geometry for the drawer, independent of HWNDs and MFC. Controls
// disappear before they overlap; all commands remain available via the menu.
#include <algorithm>
namespace MediaBrowserLayout {
struct Box {
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	bool Empty() const { return x1 <= x0 || y1 <= y0; }
	int Width() const { return x1 - x0; }
	int Height() const { return y1 - y0; }
};
constexpr int EdgeGraceDip = 24;
constexpr unsigned FastDelayMs = 20;
constexpr unsigned HideDelayMs = 80;

// Screen pixels. Allow a small overshoot only for a gesture that began
// in the view. A pointer arriving from outside must first enter the view.
inline unsigned RevealDelayMs(Box view, int x, int y, int dpi, bool allowExit = false)
{
	if (view.Empty() || x < view.x0 || y < view.y0 || y >= view.y1) return 0;
	const auto px = [dpi](int dip) { return (dip * dpi + 48) / 96; };
	const int distance = view.x1 - x; // RECT right is exclusive
	if (distance <= 0 && (!allowExit || -distance > px(EdgeGraceDip))) return 0;
	if (distance <= px(16)) return FastDelayMs;
	return distance <= std::min(px(32), view.Width() / 12) ? 90 : 0;
}

// Keep the normal grace time close to the drawer. Once the pointer has
// moved well back into the picture, let playback reclaim it promptly.
inline unsigned ExitDelayMs(Box view, int drawerLeft, int x, int y, int dpi)
{
	const int margin = (EdgeGraceDip * dpi + 48) / 96;
	const bool inView = x >= view.x0 && x < view.x1 && y >= view.y0 && y < view.y1;
	return inView && x < drawerLeft - margin ? FastDelayMs : HideDelayMs;
}

struct Plan {
	Box title, add, locate, refresh, pin, close;
	Box field, edit, clear, sort, body;
};
inline Plan Calculate(int width, int height, int dpi, bool filtering)
{
	Plan p;
	const auto px = [dpi](int dip) { return (dip * dpi + 48) / 96; };
	const int handle = std::min(width, px(6));
	const int left = handle + px(8), right = width - px(10);
	const int button = px(30), gap = px(2);
	const bool compact = height < px(158);
	const int header = px(compact ? 36 : 48);
	const int top = (header - button) / 2;
	int edge = right;
	const auto tool = [&](Box& dst, int reserve) {
		if (edge - button >= left + px(reserve) && top + button <= height) {
			dst = { edge - button, top, edge, top + button };
			edge -= button + gap;
		}
	};
	tool(p.close, 0);
	tool(p.pin, 85);
	tool(p.refresh, 145);
	tool(p.locate, 112);
	tool(p.add, 56);
	if (edge - left >= px(54) && height >= header) p.title = { left + px(2), 0, edge, header };
	int bodyTop = std::min(header, height);
	const int fieldH = px(compact ? 28 : 34);
	if (height >= header + fieldH + px(26) && right - left >= px(62)) {
		int x1 = right;
		if (right - left >= px(154) && !filtering) {
			p.sort = { right - fieldH, header, right, header + fieldH };
			x1 = p.sort.x0 - px(6);
		}
		p.field = { left, header, x1, header + fieldH };
		int textEnd = x1 - px(8);
		if (filtering && x1 - left >= px(96)) {
			p.clear = { x1 - fieldH, header, x1, header + fieldH };
			textEnd = p.clear.x0;
		}
		const int y = header + (fieldH - px(20)) / 2;
		p.edit = { left + px(30), y, textEnd, y + px(20) };
		bodyTop = std::min(height, p.field.y1 + px(compact ? 4 : 10));
	}
	p.body = { handle, bodyTop, width, height };
	return p;
}
} // namespace MediaBrowserLayout
