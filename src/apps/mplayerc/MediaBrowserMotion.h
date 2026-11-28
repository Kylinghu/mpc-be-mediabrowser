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

#include <algorithm>
#include <cmath>

// Position and velocity are normalized to the drawer width. The analytic
// critically damped solution does not depend on the frequency of timer ticks.
class MediaBrowserMotion
{
public:
	double position = 0.0;
	double velocity = 0.0;

	void Reset(double visibleFraction)
	{
		position = visibleFraction;
		velocity = 0.0;
	}

	bool Advance(bool opening, double seconds)
	{
		const double target = opening ? 1.0 : 0.0;
		const double rate = opening ? 38.0 : 46.0;
		const double offset = position - target;
		const double slope = velocity + rate * offset;
		const double decay = std::exp(-rate * seconds);
		velocity = (velocity - rate * slope * seconds) * decay;
		const double phase = target + (offset + slope * seconds) * decay;
		position = std::clamp(phase, 0.0, 1.0);
		if (phase != position) velocity = 0.0;
		if (std::abs(position - target) < 0.003 && std::abs(velocity) < 0.15) {
			Reset(target);
			return true;
		}
		return false;
	}
};
