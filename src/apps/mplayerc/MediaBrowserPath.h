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

#include <string>

namespace MediaBrowserPath {
	inline std::wstring Extended(const std::wstring& path)
	{
		if (path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0) return path;
		if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
		if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\') return L"\\\\?\\" + path;
		return path;
	}

	inline CStringW Extended(const CStringW& path)
	{
		return CStringW(Extended(std::wstring(path.GetString())).c_str());
	}

	inline CStringW Normalize(CStringW path)
	{
		path.Replace(L'/', L'\\');
		if (path.Left(8).CompareNoCase(L"\\\\?\\UNC\\") == 0) path = L"\\\\" + path.Mid(8);
		else if (path.Left(4) == L"\\\\?\\") path = path.Mid(4);
		while (path.GetLength() > 3 && path.Right(1) == L"\\") path.Truncate(path.GetLength() - 1);
		return path;
	}

	inline CStringW Join(const CStringW& folder, const CStringW& name)
	{
		return folder + (folder.Right(1) == L"\\" ? L"" : L"\\") + name;
	}

	inline bool Contains(const CStringW& folder, const CStringW& path)
	{
		if (folder.CompareNoCase(path) == 0) return true;
		const CStringW prefix = folder.Right(1) == L"\\" ? folder : folder + L"\\";
		return path.GetLength() > prefix.GetLength() && path.Left(prefix.GetLength()).CompareNoCase(prefix) == 0;
	}

	inline CStringW RootLabel(const CStringW& path, const CStringW& name)
	{
		if (!name.IsEmpty()) return name;
		const CStringW label = path.Mid(path.ReverseFind(L'\\') + 1);
		return label.IsEmpty() ? path : label;
	}
}
