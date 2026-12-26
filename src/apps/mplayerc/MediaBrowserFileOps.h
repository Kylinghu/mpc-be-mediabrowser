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

#ifdef _WIN32
#include <sherrors.h>
#endif
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <utility>

// Explicit file operations only. Never called from hover, paint or directory scan.
namespace MediaBrowserFileOps {
	struct Result {
		HRESULT hr = E_FAIL;
		bool cancelled = false;
		bool rollbackIncomplete = false;
		bool ok() const { return hr == S_OK && !cancelled; }
	};
	// A single queued video. Shell can report "aborted" for both errors
	// and cancellations, even when PerformOperations itself returned S_OK.
	struct RecycleStatus {
		HRESULT preflight = S_OK;
		std::optional<HRESULT> item;
		bool inBin = false;
		HRESULT finish = S_OK;

		Result Resolve(HRESULT performed, HRESULT queried, bool aborted) const {
			const auto cancelled = [](HRESULT hr) {
				return hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)
					|| hr == COPYENGINE_E_USER_CANCELLED || hr == COPYENGINE_S_USER_IGNORED;
			};
			if (FAILED(preflight)) return {preflight};
			// PostDeleteItem reports the actual operation, not the request.
			// A returned Recycle Bin item proves the move already happened.
			if (item && SUCCEEDED(*item) && !cancelled(*item) && inBin) return {S_OK};
			if (item && FAILED(*item) && !cancelled(*item)) return {*item};
			if ((item && cancelled(*item)) || cancelled(finish) || cancelled(performed))
				return {HRESULT_FROM_WIN32(ERROR_CANCELLED), true};
			if (FAILED(finish)) return {finish};
			if (FAILED(performed)) return {performed};
			if (FAILED(queried)) return {queried};
			if (aborted) return {HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED)};
			return {E_FAIL}; // no positive recycle receipt
		}
	};
	Result RecycleVideo(HWND owner, const CStringW& path);
	bool ValidRename(const CStringW& path, const CStringW& newName);
	using RenamedPaths = std::vector<std::pair<CStringW, CStringW>>;
	Result RenameVideo(const CStringW& path, const CStringW& newName, CStringW& destination, bool renameSubtitles, const std::set<std::wstring>& videoExtensions, RenamedPaths& renamedSubtitles);
	struct Completion { Result result; CStringW destination; RenamedPaths renamedSubtitles; };
	class Worker {
		struct State;
		std::shared_ptr<State> m_state;
	public:
		~Worker();
		void Start(HWND target, UINT message);
		void Stop();
		bool Submit(HWND owner, CStringW path, CStringW name, bool renameSubtitles, std::set<std::wstring> videoExtensions);
		std::optional<Completion> TakeResult();
	};
}
