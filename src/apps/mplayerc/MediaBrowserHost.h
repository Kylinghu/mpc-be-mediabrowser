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
#include <vector>

class CMainFrame;

struct MediaBrowserPlaybackSnapshot {
	REFERENCE_TIME position = INVALID_TIME;
	double rate = 1.0;
	int audio = -1;
	int subtitle = -1;
	bool paused = false;
};

// Only the native adapter knows about the main frame's playlist and graph.
class IMediaBrowserHost
{
public:
	virtual ~IMediaBrowserHost() = default;
	virtual HWND GetSafeHwnd() const = 0;
	virtual bool CanShowMediaBrowser() const = 0;
	virtual CRect GetVideoViewRect() const = 0;
	virtual int ScaleX(int value) const = 0;
	virtual int ScaleY(int value) const = 0;
	virtual int ScaleSystemToMonitorY(int value) const = 0;
	virtual int GetDPIX() const = 0;
	virtual void SetFocus() = 0;
	virtual void SetColorMenu(CMenu& menu) = 0;
	virtual bool IsMediaLoaded() const = 0;
	virtual bool IsMediaClosed() const = 0;
	virtual bool IsMediaBusy() const = 0;
	virtual CStringW GetCurrentMediaPath() const = 0;
	virtual MediaBrowserPlaybackSnapshot CapturePlayback() = 0;
	virtual void CloseMedia() = 0;
	virtual void ReopenFile(const CStringW& path, REFERENCE_TIME position, const MediaBrowserPlaybackSnapshot* snapshot) = 0;
	virtual void QueueFiles(const std::vector<CStringW>& files, bool replace, bool next, const CStringW& start) = 0;
	virtual CStringW ApplyFileChange(const CStringW& path, const CStringW& destination, bool successor, const std::vector<std::pair<CStringW, CStringW>>& renamedSubtitles) = 0;
	virtual void OnNativePlaybackCommand() = 0;
	virtual void OnPlaybackChanged(const CStringW& path) = 0;
};

std::unique_ptr<IMediaBrowserHost> MakeMediaBrowserHost(CMainFrame* frame);
