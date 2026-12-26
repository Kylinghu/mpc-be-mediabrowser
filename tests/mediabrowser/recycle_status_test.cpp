// Unit test of the actual single-video Shell result policy; no filesystem I/O.
// g++ -std=c++17 tests/mediabrowser/recycle_status_test.cpp -o recycle_status_test
#ifdef _WIN32
#include <windows.h>
#include <atlstr.h>
#else
#include <cstdint>
using HRESULT = std::int32_t;
using HWND = void*;
using UINT = unsigned;
struct CStringW {};
constexpr HRESULT S_OK = 0;
constexpr HRESULT E_FAIL = static_cast<HRESULT>(0x80004005u);
constexpr HRESULT COPYENGINE_E_USER_CANCELLED = static_cast<HRESULT>(0x80270000u);
constexpr HRESULT COPYENGINE_S_USER_IGNORED = 0x00270005;
constexpr int ERROR_SHARING_VIOLATION = 32, ERROR_NOT_SUPPORTED = 50;
constexpr int ERROR_OPERATION_ABORTED = 995, ERROR_CANCELLED = 1223;
constexpr HRESULT HRESULT_FROM_WIN32(int n) { return static_cast<HRESULT>(0x80070000u | n); }
constexpr bool SUCCEEDED(HRESULT hr) { return hr >= 0; }
constexpr bool FAILED(HRESULT hr) { return hr < 0; }
#endif
#include "../../src/apps/mplayerc/MediaBrowserFileOps.h"
#include <cstdio>
#include <cstdlib>

int main()
{
	using namespace MediaBrowserFileOps;
	unsigned count = 0;
	const auto expect = [&](Result result, HRESULT hr, bool cancelled = false) {
		++count;
		if (result.hr != hr || result.cancelled != cancelled || result.ok() != (hr == S_OK)) {
			std::fprintf(stderr, "Result case %u failed\n", count);
			std::exit(1);
		}
	};
	const auto locked = HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
	const auto denied = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
	const auto cancel = HRESULT_FROM_WIN32(ERROR_CANCELLED);
	RecycleStatus r;
	expect(r.Resolve(S_OK, S_OK, false), E_FAIL); // no item callback
	expect(r.Resolve(S_OK, S_OK, true), HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED));
	expect(r.Resolve(locked, S_OK, true), locked);
	expect(r.Resolve(S_OK, E_FAIL, false), E_FAIL);
	expect(r.Resolve(cancel, S_OK, true), cancel, true);
	r.preflight = denied;
	expect(r.Resolve(cancel, S_OK, true), denied); // recycling explicitly refused
	r = {};
	r.finish = locked;
	expect(r.Resolve(S_OK, S_OK, true), locked);
	r = {};
	r.item = locked;
	expect(r.Resolve(S_OK, S_OK, true), locked);
	expect(r.Resolve(cancel, S_OK, true), locked); // preserve the underlying failure
	r.item = COPYENGINE_E_USER_CANCELLED;
	expect(r.Resolve(S_OK, S_OK, true), cancel, true);
	r.item = COPYENGINE_S_USER_IGNORED;
	expect(r.Resolve(S_OK, S_OK, false), cancel, true);
	r.inBin = true;
	expect(r.Resolve(S_OK, S_OK, true), cancel, true); // skipped item is not a successful recycle
	r.inBin = false;
	r.item = S_OK;
	expect(r.Resolve(S_OK, S_OK, false), E_FAIL); // no Recycle Bin item
	r.inBin = true;
	expect(r.Resolve(S_OK, S_OK, false), S_OK);
	expect(r.Resolve(S_OK, S_OK, true), S_OK); // actual move confirmed
	r.item = locked;
	expect(r.Resolve(S_OK, S_OK, false), locked);
	std::printf("PASS %u recycle status cases\n", count);
}
