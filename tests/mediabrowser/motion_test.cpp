// Portable regression: g++ -std=c++17 -O2 motion_test.cpp -o motion_test
#include "../../src/apps/mplayerc/MediaBrowserMotion.h"
#include <cassert>
#include <iostream>

int main()
{
	MediaBrowserMotion motion;
	double previous = 0;
	for (int i = 0; i < 100; ++i) {
		motion.Advance(true, 0.010);
		assert(motion.position >= previous && motion.position <= 1.0);
		previous = motion.position;
	}
	assert(motion.position == 1 && motion.velocity == 0);
	motion.Reset(0);
	motion.Advance(true, .040);
	const double position = motion.position, velocity = motion.velocity;
	motion.Advance(false, 0.0);
	assert(std::abs(motion.position - position) < 1e-12);
	assert(std::abs(motion.velocity - velocity) < 1e-12);
	for (int i = 0; i < 100; ++i) {
		motion.Advance(false, 0.007);
		assert(motion.position >= 0.0 && motion.position <= 1.0);
	}
	assert(motion.position == 0 && motion.velocity == 0);
	MediaBrowserMotion a, b;
	a.Advance(true, .050);
	for (int i = 0; i < 5; ++i) b.Advance(true, .010);
	assert(std::abs(a.position - b.position) < 1e-12);
	assert(std::abs(a.velocity - b.velocity) < 1e-12);
	std::cout << "motion tests passed\n";
}
