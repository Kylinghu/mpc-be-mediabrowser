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
#include "MainFrm.h"
#include "MediaBrowserHost.h"
#include "MediaBrowserPath.h"
#include <optional>

class CMediaBrowserHost final : public IMediaBrowserHost
{
	CMainFrame* m_frame;
	bool m_openingRestore = false;
	CStringW m_restorePath;
	std::optional<MediaBrowserPlaybackSnapshot> m_restore;
public:
	explicit CMediaBrowserHost(CMainFrame* frame) : m_frame(frame) {}
	HWND GetSafeHwnd() const override { return m_frame->GetSafeHwnd(); }
	bool CanShowMediaBrowser() const override { return m_frame->CanShowMediaBrowser(); }
	CRect GetVideoViewRect() const override { return m_frame->GetVideoViewRect(); }
	int ScaleX(int value) const override { return m_frame->ScaleX(value); }
	int ScaleY(int value) const override { return m_frame->ScaleY(value); }
	int ScaleSystemToMonitorY(int value) const override { return m_frame->ScaleSystemToMonitorY(value); }
	int GetDPIX() const override { return m_frame->GetDPIX(); }
	void SetFocus() override { m_frame->SetFocus(); }
	void SetColorMenu(CMenu& menu) override { m_frame->SetColorMenu(menu); }
	bool IsMediaLoaded() const override { return m_frame->GetLoadState() == MLS_LOADED; }
	bool IsMediaClosed() const override { return m_frame->GetLoadState() == MLS_CLOSED; }
	bool IsMediaBusy() const override {
		return m_frame->GetLoadState() == MLS_LOADING || m_frame->GetLoadState() == MLS_CLOSING;
	}
	CStringW GetCurrentMediaPath() const override {
		if (!IsMediaLoaded()) return {};
		CStringW path = m_frame->GetCurFileName();
		if (path.IsEmpty()) path = m_frame->m_wndPlaylistBar.GetCurFileName();
		return path;
	}
	MediaBrowserPlaybackSnapshot CapturePlayback() override {
		MediaBrowserPlaybackSnapshot snapshot;
		if (IsMediaLoaded()) {
			snapshot.position = m_frame->GetPos();
			snapshot.rate = m_frame->m_PlaybackRate;
			snapshot.paused = m_frame->GetMediaState() == State_Paused;
			snapshot.audio = m_frame->GetAudioTrackIdx();
			snapshot.subtitle = m_frame->GetSubtitleTrackIdx();
		}
		return snapshot;
	}
	void CloseMedia() override { m_frame->CloseMedia(); }

	void ReopenFile(const CStringW& path, REFERENCE_TIME position, const MediaBrowserPlaybackSnapshot* snapshot) override {
		if (path.IsEmpty() || !IsMediaClosed()) return;
		m_restore.reset();
		if (snapshot) {
			m_restore = *snapshot;
			m_restorePath = MediaBrowserPath::Normalize(path);
		}
		m_openingRestore = true;
		auto& playlist = m_frame->m_wndPlaylistBar;
		if (playlist.GetCurFileName().CompareNoCase(path) != 0 && !playlist.SelectFileInPlaylist(path)) {
			auto data = std::make_unique<OpenFileData>();
			data->fi = path;
			data->rtStart = position;
			m_frame->OpenMedia(std::move(data));
		} else m_frame->OpenCurPlaylistItem(position);
		m_openingRestore = false;
		if (IsMediaClosed()) m_restore.reset();
	}
	void QueueFiles(const std::vector<CStringW>& files, bool replace, bool next, const CStringW& start) override {
		if (m_frame->m_wndPlaylistBar.QueueMediaBrowserFiles(files, replace, next, start) && replace)
			m_frame->OpenCurPlaylistItem();
	}
	CStringW ApplyFileChange(const CStringW& path, const CStringW& destination, bool successor, const std::vector<std::pair<CStringW, CStringW>>& renamedSubtitles) override {
		return m_frame->m_wndPlaylistBar.ApplyMediaBrowserFileChange(path, destination, successor, renamedSubtitles);
	}
	void OnNativePlaybackCommand() override {
		if (!m_openingRestore) m_restore.reset();
	}
	void OnPlaybackChanged(const CStringW& path) override {
		if (!m_restore || !IsMediaLoaded() || MediaBrowserPath::Normalize(path).CompareNoCase(m_restorePath) != 0) return;
		const auto snapshot = *m_restore;
		m_restore.reset();
		if (m_frame->GetPlaybackMode() != PM_FILE) return;
		if (snapshot.audio >= 0) m_frame->SetAudioTrackIdx(snapshot.audio);
		if (snapshot.subtitle >= 0) m_frame->SetSubtitleTrackIdx(snapshot.subtitle);
		if (snapshot.rate > 0.0 && std::abs(snapshot.rate - 1.0) > 0.001) m_frame->SetPlayingRate(snapshot.rate);
		if (snapshot.paused && m_frame->GetMediaState() != State_Paused) m_frame->OnPlayPause();
	}
};

std::unique_ptr<IMediaBrowserHost> MakeMediaBrowserHost(CMainFrame* frame)
{
	return std::make_unique<CMediaBrowserHost>(frame);
}
