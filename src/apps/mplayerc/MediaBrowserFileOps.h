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
