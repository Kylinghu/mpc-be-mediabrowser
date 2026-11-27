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

class CMainFrame;

// CMediaBrowserWnd
//
// Step 1 floating drawer: an owned WS_POPUP window anchored to the right edge of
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
	};

	enum BrowserState {
		MBS_HIDDEN = 0,
		MBS_PENDING_SHOW,
		MBS_VISIBLE,
		MBS_PENDING_HIDE,
		MBS_CLOSING,
	};

	static constexpr DWORD SHOW_DELAY_MS = 40;
	static constexpr DWORD HIDE_DELAY_MS = 70;
	static constexpr UINT MOTION_TICK_MS = 10;
	static constexpr double OPEN_MS = 180.0;
	static constexpr double CLOSE_MS = 150.0;
	static constexpr int    TRIGGER_DIP = 8;     // hot zone width at the view's right edge
	static constexpr int    HANDLE_DIP = 6;      // client-area width resize handle (left side)
	static constexpr int    HEADER_DIP = 32;     // top bar height
	static constexpr int    MIN_WIDTH_DIP = 220;
	static constexpr int    MAX_WIDTH_DIP = 600;

	CMainFrame* m_pMainFrame = nullptr;

	BrowserState m_state = MBS_HIDDEN;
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
	double m_motionPhase = 0.0;
	std::chrono::steady_clock::time_point m_motionTime{};
	int m_revealPx = -1;
	CRect m_motionRect{ 0, 0, 0, 0 };


	int m_savedWidthDIP = 340;                   // user's preferred width, persisted
	CRect m_anchorRect = { 0, 0, 0, 0 };         // m_wndView rect in screen coordinates

	CTreeCtrl m_tree;
	CFont m_font;
	CStringW m_rootFolder;                      // user-configured browse root (persisted)
	std::map<HTREEITEM, CStringW> m_itemPaths;  // item -> full path ("" = expansion placeholder)

	// top bar layout (client coordinates)
	CRect r_Pin = { 0, 0, 0, 0 };
	CRect r_Close = { 0, 0, 0, 0 };

	int CalcDisplayWidth() const;                // unified width clamp (pixels)
	void CalcTopBarRects();
	void LayoutChildren();

	void StartOneShotTimer(const UINT_PTR timerId, const DWORD delayMs);
	bool TimerExpired(const UINT_PTR timerId) const;
	void DisarmTimers();

	bool IsInTriggerBand(const CPoint& ptScreen) const;
	bool IsCursorOverDrawer() const;
	bool IsAutoHideFrozen() const;
	bool IsMouseCapturedInDrawer() const;

	void RequestShow();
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

	// real directory tree
	void PopulateTree();
	void PopulateFolderChildren(HTREEITEM hFolder);
	void SetRootFolder(const CStringW& path);
	void RefreshTree();
	void PlayTreeFile(const CStringW& path);
	void BrowseForRoot();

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
	void OnHostClick();
	void ShowByShortcut();
	void ToggleByUser();
	void CloseByUser();
	void ForceHide();
	bool HandleExternalMouseWheel(UINT nFlags, short zDelta, CPoint point);
	void OnViewRectChanged();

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
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnMouseLeave();
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnLButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd* pWndLostCapture);
	afx_msg BOOL OnSetCursor(CWnd* pWnd, UINT nHitTest, UINT message);
	afx_msg int OnMouseActivate(CWnd* pDesktopWnd, UINT nHitTest, UINT message);
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg BOOL OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
	afx_msg void OnTreeItemExpanding(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnTreeDblclk(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnDrawerContextMenu(CWnd* pWnd, CPoint point);
};
