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
#include <atomic>
#include <string>
#include <vector>
#include <set>
#include <cstdint>

// No HWND/CTreeCtrl, player or application settings access during enumeration.
// The notification HWND is only used to post a payload-free wakeup.
class CMediaBrowserModel
{
public:
	enum class SortMode { Name, Modified, Size };
	struct Entry {
		std::wstring name;
		bool folder = false;
		uint64_t modified = 0;
		uint64_t size = 0;
	};
	struct Request {
		uint64_t node = 0;
		uint64_t serial = 0;
		std::wstring path;
		std::set<std::wstring> videoExtensions;
		bool background = false;
		SortMode sort = SortMode::Name;
		std::shared_ptr<std::atomic_bool> cancelled;
	};
	struct Result {
		uint64_t node = 0;
		uint64_t serial = 0;
		DWORD error = ERROR_SUCCESS;
		std::vector<Entry> entries;
	};

	CMediaBrowserModel() = default;
	~CMediaBrowserModel();
	void Start(HWND target, UINT message);
	void Stop();
	bool Submit(Request request);
	void Cancel(uint64_t node);
	std::vector<Result> TakeResults();

private:
	struct State;
	std::shared_ptr<State> m_state;
	static void Worker(std::shared_ptr<State> state, unsigned lane);
	static Result Scan(const Request& request);
};

// A single notification thread monitors only a small viewport-driven set
// of fixed-drive directories. No recursive scan or polling of the disk.
class CMediaBrowserWatch
{
public:
	using Directory = std::pair<uint64_t, std::wstring>;
	~CMediaBrowserWatch();
	void Start(HWND target, UINT message);
	void Stop();
	void SetDirectories(std::vector<Directory> directories,
		CMediaBrowserModel::SortMode sort = CMediaBrowserModel::SortMode::Name);
	std::set<uint64_t> TakeChanges();

private:
	struct State;
	std::shared_ptr<State> m_state;
	static void Watch(std::shared_ptr<State> state);
};
