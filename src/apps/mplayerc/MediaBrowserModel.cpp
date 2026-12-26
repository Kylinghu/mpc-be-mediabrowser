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
#include "MediaBrowserPath.h"
#include "MediaBrowserModel.h"

#include <algorithm>
#include <map>
#include <deque>
#include <mutex>
#include <thread>
#include <Shlwapi.h>

struct CMediaBrowserModel::State {
	std::mutex mutex;
	std::deque<Request> jobs[2]; // local and remote I/O cannot starve one another
	std::map<uint64_t, std::shared_ptr<std::atomic_bool>> pending;
	std::vector<Result> results;
	HWND target = nullptr;
	UINT message = 0;
	unsigned workers[2] = {};
	bool stopped = false;
};

CMediaBrowserModel::~CMediaBrowserModel()
{
	Stop();
}

void CMediaBrowserModel::Start(HWND target, UINT message)
{
	Stop();
	m_state = std::make_shared<State>(); // never reanimate an old session
	std::lock_guard<std::mutex> lock(m_state->mutex);
	m_state->target = target;
	m_state->message = message;
	m_state->stopped = false;
}

void CMediaBrowserModel::Stop()
{
	auto state = m_state;
	if (!state) return;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->stopped = true;
	state->target = nullptr;
	for (auto& pair : state->pending) pair.second->store(true);
	state->pending.clear();
	for (auto& lane : state->jobs) lane.clear();
	state->results.clear();
	// A blocked filesystem call may not return promptly. Workers own only
	// State and immutable requests, and never capture the browser or frame.
}

bool CMediaBrowserModel::Submit(Request request)
{
	auto state = m_state;
	if (!state) return false;
	// UNC and mapped network drives use the remote lane. Avoid a filesystem
	// enumeration or existence probe on the submitting (UI) thread.
	unsigned lane = request.path.rfind(L"\\\\", 0) == 0 ? 1 : 0;
	if (!lane && request.path.size() >= 3 && request.path[1] == L':' && request.path[2] == L'\\') {
		const auto root = request.path.substr(0, 3);
		lane = ::GetDriveTypeW(root.c_str()) == DRIVE_REMOTE ? 1 : 0;
	}
	std::lock_guard<std::mutex> lock(state->mutex);
	if (state->stopped) return false;
	const auto id = request.node;
	auto& queue = state->jobs[lane];
	auto token = std::make_shared<std::atomic_bool>(false);
	request.cancelled = token;
	const auto previous = state->pending.find(id);
	if (previous != state->pending.end()) previous->second->store(true);
	for (auto& jobs : state->jobs) {
		jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
			[id](const Request& r) { return r.node == id; }), jobs.end());
	}
	state->pending[id] = token;
	if (request.background) queue.push_back(std::move(request));
	else {
		const auto firstBackground = std::find_if(queue.begin(), queue.end(),
			[](const Request& r) { return r.background; });
		queue.insert(firstBackground, std::move(request));
	}
	// One dedicated local worker and two remote workers. No unbounded
	// thread expansion if the OS is waiting for a disconnected share.
	const unsigned limit = lane ? 2 : 1;
	if (state->workers[lane] < limit) {
		++state->workers[lane];
		try {
			std::thread(&CMediaBrowserModel::Worker, state, lane).detach();
		} catch (...) {
			--state->workers[lane];
			if (!state->workers[lane]) {
				queue.erase(std::remove_if(queue.begin(), queue.end(),
					[id](const Request& r) { return r.node == id; }), queue.end());
				state->pending.erase(id);
				return false;
			}
		}
	}
	return true;
}

void CMediaBrowserModel::Cancel(uint64_t node)
{
	auto state = m_state;
	if (!state) return;
	std::lock_guard<std::mutex> lock(state->mutex);
	const auto pending = state->pending.find(node);
	if (pending != state->pending.end()) {
		pending->second->store(true);
		state->pending.erase(pending);
	}
	for (auto& jobs : state->jobs) {
		jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
			[node](const Request& r) { return r.node == node; }), jobs.end());
	}
	state->results.erase(std::remove_if(state->results.begin(), state->results.end(),
		[node](const Result& r) { return r.node == node; }), state->results.end());
}

std::vector<CMediaBrowserModel::Result> CMediaBrowserModel::TakeResults()
{
	auto state = m_state;
	if (!state) return {};
	std::lock_guard<std::mutex> lock(state->mutex);
	std::vector<Result> results;
	results.swap(state->results);
	return results;
}

void CMediaBrowserModel::Worker(std::shared_ptr<State> state, unsigned lane)
{
	for (;;) {
		Request request;
		{
			std::lock_guard<std::mutex> lock(state->mutex);
			if (state->stopped || state->jobs[lane].empty()) {
				--state->workers[lane];
				return;
			}
			request = std::move(state->jobs[lane].front());
			state->jobs[lane].pop_front();
		}
		Result result;
		try {
			result = Scan(request);
		} catch (...) {
			result.node = request.node;
			result.serial = request.serial;
			result.error = ERROR_NOT_ENOUGH_MEMORY;
		}
		std::lock_guard<std::mutex> lock(state->mutex);
		const auto pending = state->pending.find(request.node);
		if (pending != state->pending.end() && pending->second == request.cancelled) state->pending.erase(pending);
		if (!state->stopped && !request.cancelled->load()) {
			state->results.push_back(std::move(result));
			::PostMessageW(state->target, state->message, 0, 0);
		}
	}
}

namespace {
}

CMediaBrowserModel::Result CMediaBrowserModel::Scan(const Request& request)
{
	Result result;
	result.node = request.node;
	result.serial = request.serial;
	std::wstring base = MediaBrowserPath::Extended(request.path);
	std::wstring pattern = base;
	if (!pattern.empty() && pattern.back() != L'\\') pattern += L'\\';
	pattern += L'*';

	WIN32_FIND_DATAW fd{};
	HANDLE find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
		FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
	if (find == INVALID_HANDLE_VALUE && (::GetLastError() == ERROR_INVALID_PARAMETER || ::GetLastError() == ERROR_NOT_SUPPORTED)) {
		find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
	}
	if (find == INVALID_HANDLE_VALUE) {
		result.error = ::GetLastError();
		if (result.error == ERROR_FILE_NOT_FOUND) {
			const DWORD attr = ::GetFileAttributesW(base.c_str());
			if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
				result.error = ERROR_SUCCESS;
		}
		return result;
	}
	struct FindGuard {
		HANDLE handle;
		~FindGuard() { ::FindClose(handle); }
	} guard{find};

	do {
		if (request.cancelled && request.cancelled->load()) {
			result.error = ERROR_CANCELLED;
			result.entries.clear();
			return result;
		}
		std::wstring name = fd.cFileName;
		if (name == L"." || name == L"..") continue;
		const bool folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		const uint64_t modified = (uint64_t(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
		const uint64_t size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
		if (folder) {
			result.entries.push_back({std::move(name), true, modified, 0});
		} else {
			const auto dot = name.rfind(L'.');
			if (dot == std::wstring::npos) continue;
			auto ext = name.substr(dot + 1);
			std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
				return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
			});
			if (request.videoExtensions.count(ext))
				result.entries.push_back({std::move(name), false, modified, size});
		}
	} while (::FindNextFileW(find, &fd));
	const DWORD error = ::GetLastError();
	if (error != ERROR_NO_MORE_FILES) {
		result.error = error;
		result.entries.clear(); // don't apply a partial enumeration as a deletion
		return result;
	}
	std::sort(result.entries.begin(), result.entries.end(), [sort = request.sort](const Entry& a, const Entry& b) {
		if (a.folder != b.folder) return a.folder;
		if (sort == SortMode::Modified && a.modified != b.modified) return a.modified > b.modified;
		if (sort == SortMode::Size && !a.folder && a.size != b.size) return a.size > b.size;
		const int order = ::StrCmpLogicalW(a.name.c_str(), b.name.c_str());
		return order ? order < 0 : a.name < b.name;
	});
	return result;
}

struct CMediaBrowserWatch::State {
	std::mutex mutex;
	HANDLE wake = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
	HWND target = nullptr;
	UINT message = 0;
	bool stopped = false;
	bool needsRetry = false;
	DWORD filter = 0;
	std::vector<Directory> directories;
	std::set<uint64_t> changes;
	~State() { if (wake) ::CloseHandle(wake); }
};

CMediaBrowserWatch::~CMediaBrowserWatch() { Stop(); }

void CMediaBrowserWatch::Start(HWND target, UINT message)
{
	Stop();
	auto state = std::make_shared<State>();
	if (!state->wake) return;
	state->target = target;
	state->message = message;
	try {
		std::thread(&CMediaBrowserWatch::Watch, state).detach();
		m_state = std::move(state);
	} catch (...) {}
}

void CMediaBrowserWatch::Stop()
{
	auto state = std::move(m_state);
	if (!state) return;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->stopped = true;
	state->target = nullptr;
	::SetEvent(state->wake);
}

void CMediaBrowserWatch::SetDirectories(std::vector<Directory> directories, CMediaBrowserModel::SortMode sort)
{
	auto state = m_state;
	if (!state) return;
	// Downloads can write continuously. Watch metadata only when it changes
	// the visible order; name changes always matter.
	DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;
	if (sort == CMediaBrowserModel::SortMode::Size) filter |= FILE_NOTIFY_CHANGE_SIZE;
	if (sort == CMediaBrowserModel::SortMode::Modified) filter |= FILE_NOTIFY_CHANGE_LAST_WRITE;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (state->stopped || (state->filter == filter && state->directories == directories && !state->needsRetry)) return;
	state->filter = filter;
	state->directories = std::move(directories);
	state->needsRetry = false;
	::SetEvent(state->wake);
}

std::set<uint64_t> CMediaBrowserWatch::TakeChanges()
{
	auto state = m_state;
	if (!state) return {};
	std::lock_guard<std::mutex> lock(state->mutex);
	std::set<uint64_t> changes;
	changes.swap(state->changes);
	return changes;
}

void CMediaBrowserWatch::Watch(std::shared_ptr<State> state)
{
	struct Watched {
		std::wstring path;
		HANDLE handle = INVALID_HANDLE_VALUE;
	};
	std::map<uint64_t, Watched> watched;
	DWORD activeFilter = 0;
	for (;;) {
		std::vector<HANDLE> handles{state->wake};
		std::vector<uint64_t> ids;
		for (const auto& pair : watched) {
			handles.push_back(pair.second.handle);
			ids.push_back(pair.first);
		}
		const DWORD signaled = ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
		if (signaled == WAIT_OBJECT_0) {
			std::vector<Directory> directories;
			DWORD filter;
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				if (state->stopped) break;
				directories = state->directories;
				filter = state->filter;
			}
			for (auto it = watched.begin(); it != watched.end();) {
				const auto retained = std::find_if(directories.begin(), directories.end(), [&](const Directory& d) {
					return d.first == it->first && d.second == it->second.path;
				});
				if (activeFilter == filter && retained != directories.end()) ++it;
				else {
					::FindCloseChangeNotification(it->second.handle);
					it = watched.erase(it);
				}
			}
			activeFilter = filter;
			for (const auto& directory : directories) {
				if (watched.size() >= 16 || watched.count(directory.first)) continue;
				const auto& path = directory.second;
				if (path.size() < 3 || path[1] != L':' || path[2] != L'\\'
						|| ::GetDriveTypeW(path.substr(0, 3).c_str()) != DRIVE_FIXED) continue;
				HANDLE handle = ::FindFirstChangeNotificationW(MediaBrowserPath::Extended(path).c_str(), FALSE, filter);
				if (handle != INVALID_HANDLE_VALUE) {
					watched.emplace(directory.first, Watched{path, handle});
				} else {
					std::lock_guard<std::mutex> lock(state->mutex);
					state->needsRetry = true; // retry on the next viewport update, not a polling loop
				}
			}
			continue;
		}
		if (signaled < WAIT_OBJECT_0 + 1 || signaled >= WAIT_OBJECT_0 + handles.size()) break;
		const auto id = ids[signaled - WAIT_OBJECT_0 - 1];
		auto it = watched.find(id);
		if (it == watched.end()) continue;
		bool failed = false;
		if (!::FindNextChangeNotification(it->second.handle)) {
			::FindCloseChangeNotification(it->second.handle);
			watched.erase(it);
			failed = true;
		}
		std::lock_guard<std::mutex> lock(state->mutex);
		if (failed) state->needsRetry = true;
		if (!state->stopped) {
			const bool notify = state->changes.empty();
			state->changes.insert(id);
			if (notify) ::PostMessageW(state->target, state->message, 0, 0);
		}
	}
	for (const auto& pair : watched) ::FindCloseChangeNotification(pair.second.handle);
}
