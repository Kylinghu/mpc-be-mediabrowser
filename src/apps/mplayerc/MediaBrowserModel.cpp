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
#include "MediaBrowserModel.h"

#include <algorithm>
#include <deque>
#include <mutex>
#include <thread>
#include <cwctype>
#include <Shlwapi.h>

struct CMediaBrowserModel::State {
	std::mutex mutex;
	std::deque<Request> jobs;
	std::vector<Result> results;
	HWND target = nullptr;
	UINT message = 0;
	unsigned workers = 0;
	bool stopped = false;
};

CMediaBrowserModel::~CMediaBrowserModel()
{
	Stop();
}

void CMediaBrowserModel::Start(HWND target, UINT message)
{
	Stop();
	if (!m_state) m_state = std::make_shared<State>();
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
	state->jobs.clear();
	state->results.clear();
	// A blocked filesystem call may not return promptly. Workers own only
	// State and immutable requests, and never capture the browser or frame.
}

bool CMediaBrowserModel::Submit(Request request)
{
	auto state = m_state;
	if (!state) return false;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (state->stopped) return false;
	state->jobs.push_back(std::move(request));
	if (state->workers < 2) {
		++state->workers;
		try {
			std::thread(&CMediaBrowserModel::Worker, state).detach();
		} catch (...) {
			--state->workers;
			if (!state->workers) {
				state->jobs.pop_back();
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
	state->jobs.erase(std::remove_if(state->jobs.begin(), state->jobs.end(),
		[node](const Request& r) { return r.node == node; }), state->jobs.end());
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

void CMediaBrowserModel::Worker(std::shared_ptr<State> state)
{
	for (;;) {
		Request request;
		{
			std::lock_guard<std::mutex> lock(state->mutex);
			if (state->stopped || state->jobs.empty()) {
				--state->workers;
				return;
			}
			request = std::move(state->jobs.front());
			state->jobs.pop_front();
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
		if (!state->stopped) {
			state->results.push_back(std::move(result));
			::PostMessageW(state->target, state->message, 0, 0);
		}
	}
}

namespace {
	std::wstring LongPath(const std::wstring& path)
	{
		if (path.rfind(L"\\\\?\\", 0) == 0) return path;
		if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
		if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\') return L"\\\\?\\" + path;
		return path;
	}
}

CMediaBrowserModel::Result CMediaBrowserModel::Scan(const Request& request)
{
	Result result;
	result.node = request.node;
	result.serial = request.serial;
	std::wstring base = LongPath(request.path);
	std::wstring pattern = base;
	if (!pattern.empty() && pattern.back() != L'\\') pattern += L'\\';
	pattern += L'*';

	WIN32_FIND_DATAW fd{};
	HANDLE find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
		FindExSearchNameMatch, nullptr, 0);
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
		std::wstring name = fd.cFileName;
		if (name == L"." || name == L"..") continue;
		const bool folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		if (folder) {
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
				result.entries.push_back({std::move(name), true});
		} else {
			const auto dot = name.rfind(L'.');
			if (dot == std::wstring::npos) continue;
			auto ext = name.substr(dot + 1);
			std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
			if (request.videoExtensions.count(ext))
				result.entries.push_back({std::move(name), false});
		}
	} while (::FindNextFileW(find, &fd));
	const DWORD error = ::GetLastError();
	if (error != ERROR_NO_MORE_FILES) {
		result.error = error;
		result.entries.clear(); // don't apply a partial enumeration as a deletion
		return result;
	}
	std::sort(result.entries.begin(), result.entries.end(), [](const Entry& a, const Entry& b) {
		if (a.folder != b.folder) return a.folder;
		const int order = ::StrCmpLogicalW(a.name.c_str(), b.name.c_str());
		return order ? order < 0 : a.name < b.name;
	});
	return result;
}
