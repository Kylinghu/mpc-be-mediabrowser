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
#include "MediaBrowserFileOps.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <Shlwapi.h>
#include <mutex>
#include <thread>
#include <vector>
#include <algorithm>

namespace {

	HRESULT CheckFile(const CStringW& path)
	{
		if (path.Left(4) == L"\\\\.\\") return E_ACCESSDENIED;
		const DWORD attr = ::GetFileAttributesW(MediaBrowserPath::Extended(path));
		if (attr == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(::GetLastError());
		if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return E_ACCESSDENIED;
		return S_OK;
	}

	// Single-item sink: do not mistake a successful PerformOperations call
	// for a successful recycled item. Reject non-recycling transfer requests.
	class RecycleSink final : public IFileOperationProgressSink {
		LONG refs = 1;
	public:
		HRESULT itemResult = E_FAIL;
		bool recycled = false;
		STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
			if (!object) return E_POINTER;
			*object = nullptr;
			if (iid == IID_IUnknown || iid == __uuidof(IFileOperationProgressSink)) {
				*object = static_cast<IFileOperationProgressSink*>(this);
				AddRef();
				return S_OK;
			}
			return E_NOINTERFACE;
		}
		STDMETHODIMP_(ULONG) AddRef() override { return ::InterlockedIncrement(&refs); }
		STDMETHODIMP_(ULONG) Release() override {
			const ULONG count = ::InterlockedDecrement(&refs);
			if (!count) delete this;
			return count;
		}
		STDMETHODIMP StartOperations() override { return S_OK; }
		STDMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
		STDMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return E_ACCESSDENIED; }
		STDMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
		STDMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return E_ACCESSDENIED; }
		STDMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
		STDMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return E_ACCESSDENIED; }
		STDMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
		STDMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override {
			return (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) ? S_OK : E_ACCESSDENIED;
		}
		STDMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT hr, IShellItem* newItem) override {
			itemResult = hr;
			recycled = SUCCEEDED(hr) && newItem != nullptr;
			return S_OK;
		}
		STDMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return E_ACCESSDENIED; }
		STDMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
		STDMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
		STDMETHODIMP ResetTimer() override { return S_OK; }
		STDMETHODIMP PauseTimer() override { return S_OK; }
		STDMETHODIMP ResumeTimer() override { return S_OK; }
	};

	bool ValidName(const CStringW& name)
	{
		if (name.IsEmpty() || name == L"." || name == L".." || name.GetLength() > 255
				|| name.Right(1) == L"." || name.Right(1) == L" "
				|| name.FindOneOf(L"<>:\"/\\|?*") >= 0) return false;
		for (int i = 0; i < name.GetLength(); ++i) if (name[i] < 32) return false;
		CStringW stem = name.SpanExcluding(L".");
		stem.TrimRight(L' ');
		stem.MakeUpper();
		if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL") return false;
		if (stem.GetLength() == 4 && (stem.Left(3) == L"COM" || stem.Left(3) == L"LPT")
				&& stem[3] >= L'1' && stem[3] <= L'9') return false;
		return true;
	}
}

MediaBrowserFileOps::Result MediaBrowserFileOps::RecycleVideo(HWND owner, const CStringW& path)
{
	HRESULT hr = CheckFile(path);
	if (FAILED(hr)) return {hr, false};
	// Network shares and removable media do not reliably provide a recycle
	// bin. Do not silently convert this command to a permanent deletion.
	std::vector<WCHAR> volume(32768);
	if (!::GetVolumePathNameW(path, volume.data(), static_cast<DWORD>(volume.size()))
			&& !::GetVolumePathNameW(MediaBrowserPath::Extended(path), volume.data(), static_cast<DWORD>(volume.size())))
		return {HRESULT_FROM_WIN32(::GetLastError()), false};
	if (::GetDriveTypeW(volume.data()) != DRIVE_FIXED) return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), false};
	SHQUERYRBINFO info{};
	info.cbSize = sizeof(info);
	hr = ::SHQueryRecycleBinW(volume.data(), &info);
	if (FAILED(hr)) return {hr, false};

	CComPtr<IShellItem> item;
	hr = ::SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item));
	if (FAILED(hr) && path.GetLength() >= MAX_PATH)
		hr = ::SHCreateItemFromParsingName(MediaBrowserPath::Extended(path), nullptr, IID_PPV_ARGS(&item));
	if (FAILED(hr)) return {hr, false};
	CComPtr<IFileOperation> op;
	hr = op.CoCreateInstance(CLSID_FileOperation);
	if (FAILED(hr)) return {hr, false};
	hr = op->SetOwnerWindow(owner);
	if (FAILED(hr)) return {hr, false};
	// No NOCONFIRMATION, no DeleteFile fallback. If the shell cannot honor
	// recycling, the operation must fail or be cancelled.
	hr = op->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING
		| FOF_NOERRORUI | FOFX_EARLYFAILURE);
	if (FAILED(hr)) return {hr, false};
	CComPtr<IFileOperationProgressSink> sink;
	auto* status = new RecycleSink();
	sink.Attach(status);
	hr = op->DeleteItem(item, sink);
	if (FAILED(hr)) return {hr, false};
	hr = op->PerformOperations();
	BOOL aborted = FALSE;
	const HRESULT abortHr = op->GetAnyOperationsAborted(&aborted);
	if (aborted) return {HRESULT_FROM_WIN32(ERROR_CANCELLED), true};
	if (FAILED(hr)) return {hr, false};
	if (FAILED(abortHr)) return {abortHr, false};
	if (FAILED(status->itemResult)) return {status->itemResult, false};
	return {status->recycled ? S_OK : E_FAIL, false};
}

bool MediaBrowserFileOps::ValidRename(const CStringW& path, const CStringW& newName)
{
	if (!ValidName(newName)) return false;
	const int slash = path.ReverseFind(L'\\');
	if (slash < 0) return false;
	const CStringW oldName = path.Mid(slash + 1);
	const int oldDot = oldName.ReverseFind(L'.');
	const int newDot = newName.ReverseFind(L'.');
	return oldDot > 0 && newDot > 0 && oldName.Mid(oldDot).CompareNoCase(newName.Mid(newDot)) == 0;
}

namespace {
	using RenamePair = std::pair<CStringW, CStringW>;

	// Only exact basenames and conventional language/role qualifiers. Do
	// not rename arbitrary prefix matches such as Episode01-extra.srt.
	bool IsAsciiAlpha(const CStringW& value)
	{
		for (int i = 0; i < value.GetLength(); ++i) {
			if (value[i] < L'a' || value[i] > L'z') return false;
		}
		return !value.IsEmpty();
	}

	bool IsAsciiDigits(const CStringW& value)
	{
		for (int i = 0; i < value.GetLength(); ++i) {
			if (value[i] < L'0' || value[i] > L'9') return false;
		}
		return !value.IsEmpty();
	}

	bool IsBcp47Tag(const CStringW& token)
	{
		// Accept language[-script][-region] such as en, eng, zh-CN, zh-Hans,
		// zh-Hans-CN, sr-Latn-RS, es-419.
		std::vector<CStringW> parts;
		int pos = 0;
		while (pos <= token.GetLength()) {
			int dash = token.Find(L'-', pos);
			if (dash < 0) dash = token.GetLength();
			const CStringW part = token.Mid(pos, dash - pos);
			if (part.IsEmpty()) return false;
			parts.push_back(part);
			pos = dash + 1;
		}
		if (parts.empty() || parts.size() > 3) return false;
		if (parts[0].GetLength() < 2 || parts[0].GetLength() > 3 || !IsAsciiAlpha(parts[0])) return false;
		if (parts.size() == 1) return true;
		if (parts.size() == 2) {
			const auto& second = parts[1];
			if ((second.GetLength() == 2 || second.GetLength() == 4) && IsAsciiAlpha(second)) return true;
			if (second.GetLength() == 3 && IsAsciiDigits(second)) return true;
			return false;
		}
		const auto& script = parts[1];
		const auto& region = parts[2];
		return script.GetLength() == 4 && IsAsciiAlpha(script)
			&& ((region.GetLength() == 2 && IsAsciiAlpha(region))
				|| (region.GetLength() == 3 && IsAsciiDigits(region)));
	}

	bool SubtitleQualifier(CStringW suffix)
	{
		if (suffix.IsEmpty()) return true;
		if (suffix[0] != L'.') return false;
		// Tokenize sets the position to the string end after the final
		// token, so a Tokenize loop always observes an extra empty token
		// and would reject every valid suffix. Split on '.' directly
		// instead; consecutive dots yield empty segments and are rejected.
		int start = 1;
		while (start <= suffix.GetLength()) {
			int end = suffix.Find(L'.', start);
			if (end < 0) end = suffix.GetLength();
			CStringW token = suffix.Mid(start, end - start);
			token.MakeLower();
			if (token.IsEmpty()) return false;
			if (token == L"forced" || token == L"default" || token == L"sdh" || token == L"hi"
					|| token == L"cc" || token == L"chs" || token == L"cht"
					|| token == L"sc" || token == L"tc" || token == L"gb" || token == L"big5") {
				start = end + 1;
				continue;
			}
			if (!IsBcp47Tag(token)) return false;
			start = end + 1;
		}
		return true;
	}

	bool SubtitleExt(const CStringW& ext)
	{
		for (LPCWSTR known : {L".ass", L".srt", L".ssa", L".sub", L".idx", L".vtt", L".sup", L".smi", L".sami"})
			if (ext.CompareNoCase(known) == 0) return true;
		return false;
	}

	HRESULT CollectSubtitles(const CStringW& path, const CStringW& newName, std::vector<RenamePair>& pairs, const std::set<std::wstring>& videoExtensions)
	{
		const int slash = path.ReverseFind(L'\\');
		const CStringW folder = path.Left(slash + 1);
		const CStringW oldName = path.Mid(slash + 1);
		const CStringW stem = oldName.Left(oldName.ReverseFind(L'.'));
		const CStringW newStem = newName.Left(newName.ReverseFind(L'.'));
		WIN32_FIND_DATAW data{};
		HANDLE find = ::FindFirstFileExW(MediaBrowserPath::Extended(folder + L"*"), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
		if (find == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(::GetLastError());
		struct Guard { HANDLE handle; ~Guard() { ::FindClose(handle); } } guard{find};
		std::vector<CStringW> candidates, otherStems;
		do {
			if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
			const CStringW filename = data.cFileName;
			const int dot = filename.ReverseFind(L'.');
			if (dot <= 0) continue;
			const CStringW base = filename.Left(dot);
			if (!SubtitleExt(filename.Mid(dot))) {
				CStringW extension = filename.Mid(dot + 1);
				extension.MakeLower();
				if (filename.CompareNoCase(oldName) != 0 && videoExtensions.count(extension.GetString())) otherStems.push_back(base);
				continue;
			}
			if (base.Left(stem.GetLength()).CompareNoCase(stem) == 0
					&& SubtitleQualifier(base.Mid(stem.GetLength()))) candidates.push_back(filename);
		} while (::FindNextFileW(find, &data));
		const DWORD error = ::GetLastError();
		if (error != ERROR_NO_MORE_FILES) return HRESULT_FROM_WIN32(error);
		for (const auto& filename : candidates) {
			const auto base = filename.Left(filename.ReverseFind(L'.'));
			// If another file owns this basename, leave it untouched. This is
			// conservative for two media versions sharing the same subtitles.
			if (std::any_of(otherStems.begin(), otherStems.end(), [&](const CStringW& other) {
				return other.CompareNoCase(base) == 0 || other.CompareNoCase(stem) == 0;
			})) continue;
			pairs.emplace_back(folder + filename, folder + newStem + filename.Mid(stem.GetLength()));
		}
		return S_OK;
	}
}

MediaBrowserFileOps::Result MediaBrowserFileOps::RenameVideo(
	const CStringW& path, const CStringW& newName, CStringW& destination, bool renameSubtitles,
	const std::set<std::wstring>& videoExtensions, RenamedPaths& renamedSubtitles)
{
	destination.Empty();
	renamedSubtitles.clear();
	if (!ValidRename(path, newName)) return {HRESULT_FROM_WIN32(ERROR_INVALID_NAME), false};
	const int slash = path.ReverseFind(L'\\');
	const CStringW target = path.Left(slash + 1) + newName;
	if (path == target) { destination = target; return {S_OK, false}; }
	const HRESULT hr = CheckFile(path);
	if (FAILED(hr)) return {hr, false};

	std::vector<RenamePair> pairs;
	if (renameSubtitles) {
		const HRESULT collect = CollectSubtitles(path, newName, pairs, videoExtensions);
		if (FAILED(collect)) return {collect, false};
	}
	// Move the actual video last. If a subtitle operation fails the video
	// remains at its original path, and completed sidecars are rolled back.
	pairs.emplace_back(path, target);
	for (const auto& pair : pairs) {
		if (pair.first.CompareNoCase(pair.second) == 0) continue;
		const DWORD attr = ::GetFileAttributesW(MediaBrowserPath::Extended(pair.second));
		if (attr != INVALID_FILE_ATTRIBUTES) return {HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), false};
	}
	size_t moved = 0;
	for (; moved < pairs.size(); ++moved) {
		const auto& pair = pairs[moved];
		if (pair.first == pair.second) continue;
		if (!::MoveFileExW(MediaBrowserPath::Extended(pair.first), MediaBrowserPath::Extended(pair.second), 0)) {
			const HRESULT error = HRESULT_FROM_WIN32(::GetLastError());
			bool rollbackIncomplete = false;
			while (moved) {
				const auto& done = pairs[--moved];
				if (done.first != done.second && !::MoveFileExW(MediaBrowserPath::Extended(done.second), MediaBrowserPath::Extended(done.first), 0))
					rollbackIncomplete = true;
			}
			return {error, false, rollbackIncomplete};
		}
	}
	pairs.pop_back();
	renamedSubtitles = std::move(pairs);
	destination = target;
	return {S_OK, false};
}

struct MediaBrowserFileOps::Worker::State {
	std::mutex mutex;
	HWND target = nullptr;
	UINT message = 0;
	bool stopped = false;
	bool active = false;
	std::optional<Completion> result;
};

MediaBrowserFileOps::Worker::~Worker() { Stop(); }

void MediaBrowserFileOps::Worker::Start(HWND target, UINT message)
{
	Stop();
	m_state = std::make_shared<State>();
	m_state->target = target;
	m_state->message = message;
}

void MediaBrowserFileOps::Worker::Stop()
{
	auto state = m_state;
	if (!state) return;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->stopped = true;
	state->target = nullptr;
	state->result.reset();
}

bool MediaBrowserFileOps::Worker::Submit(HWND owner, CStringW path, CStringW name, bool renameSubtitles, std::set<std::wstring> videoExtensions)
{
	auto state = m_state;
	if (!state) return false;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (state->stopped || state->active) return false;
	state->active = true;
	try {
		std::thread([state, owner, path = std::move(path), name = std::move(name), renameSubtitles, videoExtensions = std::move(videoExtensions)]() {
			Completion completion;
			const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			try {
				if (name.IsEmpty()) {
					completion.result = SUCCEEDED(com) ? RecycleVideo(owner, path) : Result{com, false};
				} else {
					completion.result = RenameVideo(path, name, completion.destination, renameSubtitles, videoExtensions, completion.renamedSubtitles);
				}
			} catch (...) {
				completion.result = {E_FAIL, false};
			}
			if (SUCCEEDED(com)) ::CoUninitialize();
			std::lock_guard<std::mutex> resultLock(state->mutex);
			state->active = false;
			if (!state->stopped) {
				state->result = std::move(completion);
				::PostMessageW(state->target, state->message, 0, 0);
			}
		}).detach();
	} catch (...) {
		state->active = false;
		return false;
	}
	return true;
}

std::optional<MediaBrowserFileOps::Completion> MediaBrowserFileOps::Worker::TakeResult()
{
	auto state = m_state;
	if (!state) return {};
	std::lock_guard<std::mutex> lock(state->mutex);
	auto result = std::move(state->result);
	state->result.reset();
	return result;
}
