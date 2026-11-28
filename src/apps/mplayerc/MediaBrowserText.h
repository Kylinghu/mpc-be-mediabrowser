#pragma once

// A missing translation falls back to the strings in the main executable.
inline CStringW BrowserText(UINT id)
{
	CStringW value = ResStr(id);
	if (!value.IsEmpty()) return value;
	LPWSTR text = nullptr;
	const int length = ::LoadStringW(::GetModuleHandleW(nullptr), id, reinterpret_cast<LPWSTR>(&text), 0);
	return length > 0 ? CStringW(text, length) : CStringW();
}
