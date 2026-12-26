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

#include <chrono>
#include <map>
#include <deque>
#include "MediaBrowserModel.h"
#include "MediaBrowserFileOps.h"
#include "MediaBrowserHost.h"
#include "MediaBrowserMotion.h"

class CMainFrame;

// CMediaBrowserWnd
//
// Native floating drawer: an owned WS_POPUP window anchored to the right edge of
// the video view. It never participates in MFC docking, never resizes the video
// canvas and never touches the render pipeline. Show/hide is driven by the host
// frame's mouse stream (edge trigger) and by one-shot deadline-checked timers.

class CMediaBrowserWnd : public CWnd
{
	DECLARE_DYNAMIC(CMediaBrowserWnd)

private:
	enum : UINT_PTR {
		TIMER_SHOW = 1,
		TIMER_HIDE = 2,
		TIMER_MOTION = 3,  // armed only during a transition
		TIMER_TREE_UPDATE = 4, // armed only while applying a result
		TIMER_FILTER = 5,
		TIMER_FILE_RESULT = 6,
		TIMER_WATCH_REFRESH = 7,
	};

	enum BrowserState {
		MBS_HIDDEN = 0,
		MBS_PENDING_SHOW,
		MBS_VISIBLE,
		MBS_PENDING_HIDE,
		MBS_CLOSING,
	};

	static constexpr DWORD HIDE_DELAY_MS = 80;
	static constexpr UINT MOTION_TICK_MS = 10;
	static constexpr int    HANDLE_DIP = 6;      // client-area width resize handle (left side)
	static constexpr int    MIN_WIDTH_DIP = 220;
	static constexpr int    MAX_WIDTH_DIP = 600;

	std::unique_ptr<IMediaBrowserHost> m_host;

	BrowserState m_state = MBS_HIDDEN;
	ULONGLONG m_hoverSince = 0;                  // start of the current uninterrupted hover
	ULONGLONG m_timerDeadline = 0;               // GetTickCount64 deadline of the armed one-shot timer

	bool m_bPinned = false;                      // Pin button: freeze auto-hide
	bool m_bInteractionLocked = false;           // width drag or other capture-driven interaction
	bool m_bSuppressAutoShowUntilLeave = false;  // after user close: no auto show before leaving the trigger band
	bool m_bOpenedByShortcut = false;            // shortcut-opened: no auto-hide before first mouse entry
	bool m_bRoutingWheel = false;
	bool m_bDraggingWidth = false;
	CPoint m_closePointer{ -1, -1 }; // actual cursor at explicit close
	bool m_manualClosing = false;
	bool m_motionActive = false;
	bool m_motionOpening = false;
	MediaBrowserMotion m_motion;
	std::shared_ptr<int> m_windowSession;
	std::chrono::steady_clock::time_point m_motionTime{};
	int m_bodyOffset = 0; // X translation of the active native list inside the fixed popup
	CRect m_motionRect{ 0, 0, 0, 0 };


	int m_savedWidthDIP = 340;                   // user's preferred width, persisted
	CRect m_anchorRect = { 0, 0, 0, 0 };         // m_wndView rect in screen coordinates

	CTreeCtrl m_tree;
	CEdit m_search;
	CListBox m_searchResults;
	CBrush m_searchBrush;
	CBrush m_bodyBrush;
	CToolTipCtrl m_tips;
	struct Palette {
		COLORREF background, foreground, muted, divider, field, hover, selected, accent, active;
	} m_colors{};
	CFont m_titleFont, m_strongFont, m_metaFont;
	HTREEITEM m_hotTreeItem = nullptr;
	int m_hotResult = -1;
	enum class Glyph { Add, Refresh, Locate, Pin, Close, Search, Sort, Video, Folder, Playing, Clock, Right, Down };
	void DrawGlyph(CDC& dc, Glyph icon, CPoint center, COLORREF color);
	void DrawMediaRow(CDC& dc, CRect row, HTREEITEM item, int textLeft, bool selected, bool hot, bool result);
	void UpdateRowHover(HWND hwnd, const CPoint* pt);
	void ShowSortMenu();
	int HitTool(CPoint point) const;
	bool m_searchDirty = false;
	bool m_filterActive = false;
	std::vector<uint64_t> m_searchIds;
	CFont m_font;
	enum class NodeKind { Root, Folder, Video };
	enum class LoadState { Unloaded, Loading, Loaded, Failed };
	enum class PlayMode { Single, Siblings, FromHere, Folder, Next, Append };
	struct Node {
		uint64_t id = 0;
		CStringW path;
		NodeKind kind = NodeKind::Folder;
		LoadState state = LoadState::Unloaded;
		uint64_t serial = 0;
		ULONGLONG lastScan = 0;
		HTREEITEM status = nullptr;
	};
	struct ApplyJob {
		CMediaBrowserModel::Result result;
		HTREEITEM collect = nullptr;
		HTREEITEM after = TVI_FIRST;
		std::map<std::wstring, HTREEITEM> existing;
		size_t index = 0;
		bool collected = false;
	};
	struct PlayIntent {
		uint64_t parent = 0;
		PlayMode mode = PlayMode::Folder;
		CStringW selected;
	};

	static constexpr UINT WM_SCAN_READY = WM_APP + 0x511;
	static constexpr UINT WM_RENAME_READY = WM_APP + 0x512;
	static constexpr UINT WM_FILE_READY = WM_APP + 0x513;
	static constexpr UINT WM_WATCH_READY = WM_APP + 0x514;
	CMediaBrowserModel m_model;
	CMediaBrowserWatch m_watch;
	std::set<uint64_t> m_watchDirty;
	std::deque<CStringW> m_restorePaths;
	CStringW m_restoreSelection, m_restoreTop;
	std::set<uint64_t> m_restoreRetried;
	std::map<std::wstring, REFERENCE_TIME> m_historyPositions;
	ULONGLONG m_historyTick = 0;
	std::map<HTREEITEM, Node> m_nodes;
	std::map<uint64_t, HTREEITEM> m_nodeItems;
	std::deque<CMediaBrowserModel::Result> m_scanResults;
	std::unique_ptr<ApplyJob> m_apply;
	uint64_t m_nextNode = 0;
	uint64_t m_nextSerial = 0;
	HTREEITEM m_hint = nullptr;
	bool m_treeUpdateArmed = false;
	bool m_openSession = false;
	bool m_firstOpen = true;
	bool m_menuActive = false;
	bool m_labelEditing = false;
	bool m_fileOperationActive = false;
	bool m_closeAfterFileOperation = false;
	struct FileChange {
		CStringW path, sibling;
		MediaBrowserPlaybackSnapshot playback;
		uint64_t playbackGeneration = 0;
		bool current = false, deleting = false, playNext = false;
	};
	MediaBrowserFileOps::Worker m_fileWorker;
	std::unique_ptr<FileChange> m_fileChange;
	uint64_t m_playbackGeneration = 0;
	uint64_t m_renameNode = 0;
	CStringW m_renameName;
	CStringW m_selectAfterRefresh;
	bool m_highlightDirty = false;
	std::set<HTREEITEM> m_highlighted;
	bool m_locatePending = false;
	bool m_followSuspended = false;
	CStringW m_currentPath;
	std::set<uint64_t> m_locateRetried;
	std::unique_ptr<PlayIntent> m_playIntent;

	// top bar layout (client coordinates)
	int m_hoverButton = 0;
	void UpdateButtonHover(CPoint point);
	CRect r_Add = { 0, 0, 0, 0 };
	CRect r_Refresh = { 0, 0, 0, 0 };
	CRect r_Locate = { 0, 0, 0, 0 };
	CRect r_Pin = { 0, 0, 0, 0 };
	CRect r_Close = { 0, 0, 0, 0 };
	CRect r_Title{}, r_Field{}, r_Edit{}, r_Clear{}, r_Sort{}, r_Body{};

	int CalcDisplayWidth() const;                // unified width clamp (pixels)
	void CalcTopBarRects();
	void LayoutChildren();
	void ScheduleFilter();
	void ApplyFilter();

	void StartOneShotTimer(const UINT_PTR timerId, const DWORD delayMs);
	bool TimerExpired(const UINT_PTR timerId) const;
	void DisarmTimers();

	DWORD RevealDelayAt(const CPoint& ptScreen, bool allowExit = false) const;
	bool IsCursorOverDrawer() const;
	bool IsAutoHideFrozen() const;
	bool IsMouseCapturedInDrawer() const;

	void RequestShow(DWORD delayMs);
	void RequestHide();
	void HideDrawer(bool bSuppressAutoShow = false, bool restoreFocus = true);
	void UpdatePosition();
	CRect OpenRect() const;
	bool PointerInOpenRect() const;
	void StartMotion(bool opening);
	void TickMotion();
	bool ApplyMotionFrame();
	void StopMotion();
	void FinishMotion();

	// File tree and explicit native playlist operations.
	void PopulateTree();
	HTREEITEM InsertNode(const CStringW& name, const CStringW& path, NodeKind kind,
		HTREEITEM parent, HTREEITEM after = TVI_LAST);
	void SetStatus(HTREEITEM item, LPCWSTR text);
	static std::set<std::wstring> VideoExtensions();
	void QueueScan(HTREEITEM item, bool background = false);
	void ScheduleTreeUpdate();
	void StopTreeUpdate();
	void ApplyTreeBatch();
	void FinishDirectory(HTREEITEM item, bool success);
	void BeginBrowseSession();
	void OnDrawerOpened();
	void RefreshTree(bool all = false, bool force = true);
	void SetSortMode(int sort);
	void AddRootFolder(const CStringW& path);
	void BrowseForRoot();
	void RemoveRoot(HTREEITEM item);
	void DeleteVideo(HTREEITEM item, bool playNext);
	void ExecuteFileChange(uint64_t id, const CStringW& newName, bool playNext);
	void FinishFileChange();
	void EndFileChange();
	void InvalidateFolder(HTREEITEM item);
	void ReopenBrowserFile(const CStringW& path, REFERENCE_TIME position, const MediaBrowserPlaybackSnapshot* snapshot = nullptr);
	void UpdateFileNodes(const CStringW& oldPath, const CStringW& newPath);
	void MoveRoot(HTREEITEM item, int delta);
	void PlayNode(HTREEITEM item, PlayMode mode);
	void ExecuteFolderPlay(HTREEITEM folder, PlayMode mode, const CStringW& selected);
	void QueuePlayback(const std::vector<CStringW>& files, PlayMode mode, const CStringW& start);
	void TryPlayResult(const CMediaBrowserModel::Result& result);
	void UpdateHighlight();
	void LocateCurrent();
	void ContinueLocate();
	HTREEITEM FindOrLoadPath(const CStringW& path, std::set<uint64_t>& retried, bool& waiting);
	void LoadBrowseState();
	void SaveBrowseState();
	void ContinueRestore();
	void CancelRestore();
	void UpdateWatch();
	void ApplyWatchChanges();
	void RefreshHistory();
	HTREEITEM ItemById(uint64_t id) const;

	void ScaleFonts();
	void ApplyTheme();
	void ResetInteraction();
	void EndWidthDrag(bool saveWidth);
	void OnPointerEntered(const wchar_t* reason);
	void RecheckAutoHide();
	void TrackPointer(HWND hwnd, bool nonClient = false);
	void TrackCurrentPointer();
	void ScrollTree(UINT nFlags, short delta, CPoint pt);
	static LRESULT CALLBACK TreeSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data);

public:
	CMediaBrowserWnd(CMainFrame* pMainFrame);
	~CMediaBrowserWnd();

	BOOL Create(CWnd* pOwnerWnd);

	// host (CMainFrame) integration points
	bool IsDrawerVisible() const { return ::IsWindow(m_hWnd) && IsWindowVisible(); }
	void OnHostMouseMove(const CPoint& ptScreen);
	void OnHostMouseLeave(const CPoint& lastInView);
	void OnHostClick();
	void ShowByShortcut();
	void ToggleByUser();
	void CloseByUser();
	void ForceHide();
	bool HandleExternalMouseWheel(UINT nFlags, short zDelta, CPoint point);
	void OnViewRectChanged();
	void OnPlaybackChanged(const CStringW& path);
	void CancelPendingPlayback() { m_playIntent.reset(); ++m_playbackGeneration; if (m_host) m_host->OnNativePlaybackCommand(); }
	bool IsFileOperationActive() const { return m_fileOperationActive; }
	bool DeferCloseWhileFileOperation() { if (!m_fileOperationActive) return false; m_closeAfterFileOperation = true; return true; }
	bool IsEditingRootLabel() const { return m_labelEditing; }
	bool IsSearchInputWindow(HWND hwnd) const { return hwnd && hwnd == m_search.GetSafeHwnd(); }
	bool OwnsKeyboardWindow(HWND hwnd) const { return ::IsWindow(m_hWnd) && (hwnd == m_hWnd || ::IsChild(m_hWnd, hwnd)); }
	BOOL HandleBrowserKey(MSG* msg);

	// settings changed (width / theme / DPI / enable)
	void OnSettingsChanged();

protected:
	DECLARE_MESSAGE_MAP()

	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);
	virtual BOOL PreTranslateMessage(MSG* pMsg);

	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnDestroy();
	afx_msg void OnTimer(UINT_PTR nIDEvent);
	afx_msg void OnPaint();
	afx_msg HBRUSH OnCtlColor(CDC* dc, CWnd* wnd, UINT type);
	afx_msg void OnDrawItem(int id, LPDRAWITEMSTRUCT item);
	afx_msg void OnMeasureItem(int id, LPMEASUREITEMSTRUCT item);
	afx_msg void OnSearchChange();
	afx_msg void OnSearchPlay();
	afx_msg void OnTreeCustomDraw(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnDropFiles(HDROP drop);
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnLButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd* pWndLostCapture);
	afx_msg BOOL OnSetCursor(CWnd* pWnd, UINT nHitTest, UINT message);
	afx_msg int OnMouseActivate(CWnd* pDesktopWnd, UINT nHitTest, UINT message);
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
	afx_msg void OnTreeItemExpanding(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnTreeDblclk(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg LRESULT OnScanReady(WPARAM, LPARAM);
	afx_msg LRESULT OnRenameReady(WPARAM, LPARAM);
	afx_msg LRESULT OnFileReady(WPARAM, LPARAM);
	afx_msg LRESULT OnWatchReady(WPARAM, LPARAM);
	afx_msg void OnTreeItemExpanded(NMHDR*, LRESULT*);
	afx_msg void OnTreeDelete(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnTreeInfoTip(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnTreeBeginLabelEdit(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnTreeEndLabelEdit(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnContextMenu(CWnd* pWnd, CPoint point);
};
