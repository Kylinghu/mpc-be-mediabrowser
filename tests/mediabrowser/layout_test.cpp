// g++ -std=c++17 -O2 layout_test.cpp -o layout_test
#include "../../src/apps/mplayerc/MediaBrowserLayout.h"
#include <cassert>
#include <iostream>
using namespace MediaBrowserLayout;

static bool inside(Box a, Box b)
{
	return a.Empty() || (a.x0 >= b.x0 && a.x1 <= b.x1 && a.y0 >= b.y0 && a.y1 <= b.y1);
}
static bool apart(Box a, Box b)
{
	return a.Empty() || b.Empty() || a.x1 <= b.x0 || b.x1 <= a.x0 || a.y1 <= b.y0 || b.y1 <= a.y0;
}
int main()
{
	int cases = 0;
	for (int dpi : {96, 108, 120, 144, 168, 192, 216, 240, 288, 384}) {
		// Work from the viewport's right edge even on a negative-origin
		// display. Window chrome and adjacent displays must stay inert.
		const auto px = [dpi](int dip) { return (dip * dpi + 48) / 96; };
		for (int right : {-100, 850, 1920, 3840}) {
			for (int dip : {240, 384, 800, 1920}) {
				const Box view{right - px(dip), -120, right, 560};
				const int band = std::min(px(32), view.Width() / 12);
				assert(!RevealDelayMs(view, right, 0, dpi));
				assert(!RevealDelayMs(view, right - 1, -121, dpi));
				assert(!RevealDelayMs(view, right - 1, 560, dpi));
				assert(RevealDelayMs(view, right - 1, -120, dpi) == 20);
				assert(RevealDelayMs(view, right - px(16), 559, dpi) == 20);
				assert(RevealDelayMs(view, right - px(16) - 1, 0, dpi) == 90);
				assert(!RevealDelayMs(view, right + 1, 0, dpi));
				assert(RevealDelayMs(view, right, 0, dpi, true) == 20);
				assert(RevealDelayMs(view, right + px(24), 0, dpi, true) == 20);
				assert(!RevealDelayMs(view, right + px(24) + 1, 0, dpi, true));
				assert(!RevealDelayMs(view, right + 1, 560, dpi, true));
				assert(RevealDelayMs(view, right - band, 0, dpi) == 90);
				assert(!RevealDelayMs(view, right - band - 1, 0, dpi));

				const int left = right - view.Width() / 2;
				assert(ExitDelayMs(view, left, left - px(24), 0, dpi) == 80);
				assert(ExitDelayMs(view, left, left - px(24) - 1, 0, dpi) == 20);
				assert(ExitDelayMs(view, left, view.x0, 0, dpi) == 20);
				assert(ExitDelayMs(view, left, view.x0 - 1, 0, dpi) == 80);
				assert(ExitDelayMs(view, left, view.x0, view.y1, dpi) == 80);
				assert(ExitDelayMs(view, left, right + px(8), 0, dpi) == 80);
			}
		}
		assert(!RevealDelayMs({}, 0, 0, dpi));
		assert(!RevealDelayMs({0, 0, 4, 60}, -1, 5, dpi));
		assert(RevealDelayMs({0, 0, 4, 60}, 0, 5, dpi) == 20);
		for (int dip = 0; dip <= 600; ++dip) {
			for (int h : {0, 22, 32, 60, 89, 90, 96, 120, 157, 158, 256, 420, 860}) {
				for (bool filtering : {false, true}) {
					const Box window{0, 0, dip * dpi / 96, h * dpi / 96};
					const auto p = Calculate(window.x1, window.y1, dpi, filtering);
					const Box parts[] = {p.title, p.add, p.locate, p.refresh, p.pin, p.close, p.field, p.sort, p.body};
					for (const auto& a : parts) {
						assert(a.Width() >= 0 && a.Height() >= 0 && inside(a, window));
						for (const auto& b : parts) if (&a != &b) assert(apart(a, b));
					}
					assert(inside(p.edit, p.field) && inside(p.clear, p.field) && apart(p.edit, p.clear));
					if (dip >= 220 && h >= 96) {
						assert(!p.add.Empty() && !p.pin.Empty() && !p.close.Empty());
						assert(!p.edit.Empty() && !p.body.Empty());
						assert(p.clear.Empty() == !filtering && p.sort.Empty() == filtering);
					}
					if (dip >= 340 && h >= 158) {
						assert(!p.title.Empty() && !p.locate.Empty() && !p.refresh.Empty());
					}
					++cases;
				}
			}
		}
	}
	std::cout << cases << " layout cases passed\n";
}
