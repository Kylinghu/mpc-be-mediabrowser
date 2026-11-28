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
#include "MediaBrowserFileOps.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <Shlwapi.h>

namespace {
	CStringW LongPath(const CStringW& path)
	{
		if (path.Left(4) == L"\\\\?\\") return path;
		if (path.Left(2) == L"\\\\") return L"\\\\?\\UNC\\" + path.Mid(2);
		if (path.GetLength() >= 3 && path[1] == L':' && path[2] == L'\\') return L"\\\\?\\" + path;
		return path;
	}

	HRESULT CheckFile(const CStringW& path)
	{
		const DWORD attr = ::GetFileAttributesW(LongPath(path));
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
	WCHAR volume[MAX_PATH]{};
	if (!::GetVolumePathNameW(LongPath(path), volume, _countof(volume)))
		return {HRESULT_FROM_WIN32(::GetLastError()), false};
	if (::GetDriveTypeW(volume) != DRIVE_FIXED) return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), false};
	SHQUERYRBINFO info{};
	info.cbSize = sizeof(info);
	hr = ::SHQueryRecycleBinW(volume, &info);
	if (FAILED(hr)) return {hr, false};

	CComPtr<IShellItem> item;
	hr = ::SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item));
	if (FAILED(hr) && path.GetLength() >= MAX_PATH)
		hr = ::SHCreateItemFromParsingName(LongPath(path), nullptr, IID_PPV_ARGS(&item));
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

MediaBrowserFileOps::Result MediaBrowserFileOps::RenameVideo(
	const CStringW& path, const CStringW& newName, CStringW& destination)
{
	destination.Empty();
	if (!ValidName(newName)) return {HRESULT_FROM_WIN32(ERROR_INVALID_NAME), false};
	const int slash = path.ReverseFind(L'\\');
	if (slash < 0) return {E_INVALIDARG, false};
	const CStringW oldName = path.Mid(slash + 1);
	const int oldDot = oldName.ReverseFind(L'.');
	const int newDot = newName.ReverseFind(L'.');
	if (oldDot < 0 || newDot < 0 || oldName.Mid(oldDot).CompareNoCase(newName.Mid(newDot)) != 0)
		return {HRESULT_FROM_WIN32(ERROR_INVALID_NAME), false};
	destination = path.Left(slash + 1) + newName;
	if (path == destination) return {S_OK, false};
	const HRESULT hr = CheckFile(path);
	if (FAILED(hr)) return {hr, false};
	// No overwrite, no copy/delete fallback, and no implicit extension change.
	if (!::MoveFileExW(LongPath(path), LongPath(destination), 0))
		return {HRESULT_FROM_WIN32(::GetLastError()), false};
	return {S_OK, false};
}
