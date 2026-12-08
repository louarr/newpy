/* =========================================================================
 * NewPy Runtime: Win32 DockHost Control (split from newpy_gui.c)
 * ========================================================================= */

#include "newpy_gui_internal.h"

#ifdef _WIN32
/* ---- DockHost (Left / Right / Bottom / Top / Center + Tabbed Dock Groups + Resize + Float/Redock) ---- */
#define NP_MAX_DOCK_PANES 24

typedef struct NpGuiDockHost NpGuiDockHost;
typedef struct NpGuiDockZone NpGuiDockZone;

typedef struct NpGuiDockPane {
    NpGuiDockHost* host;
    int index;
    int side; /* 0=left, 1=right, 2=bottom, 3=top, 4=center */
    int size;
    int floating;
    int closed;
    char* title;
    NpGuiWindow* content;
    HWND float_win;
    int float_moving; /* distinguish move vs resize on floating tool window */
} NpGuiDockPane;

struct NpGuiDockZone {
    NpGuiDockHost* host;
    int side; /* 0=left, 1=right, 2=bottom, 3=top, 4=center */
    int size;
    int active_pane; /* index into host->panes[] or -1 */
    HWND header;
    HWND btn_float;
    HWND btn_close;
    HWND tabbar;
    RECT zone_rc;
    RECT grip_rc;
    int origin;
    int drag_pending;
    int drag_pane_idx;
    POINT drag_start;
    RECT tab_rects[NP_MAX_DOCK_PANES];
    int tab_panes[NP_MAX_DOCK_PANES];
    int tab_count;
};

struct NpGuiDockHost {
    NpGuiWindow* root;
    HWND hwnd;
    HFONT font;
    HFONT bold_font;
    NpGuiWindow* center;
    int count;
    NpGuiDockPane* panes[NP_MAX_DOCK_PANES];
    NpGuiDockZone zones[5];
    int drag_zone; /* 0..3 or -1 */
    HWND overlay;
    int hover_side; /* -1=none, 0=left, 1=right, 2=bottom, 3=top, 4=center */
    NpGuiClickFn on_tab_change;
};

static int np_gui_dock_parse_side(const char* side) {
    if (!side) return 0;
    if (strcmp(side, "right") == 0) return 1;
    if (strcmp(side, "bottom") == 0) return 2;
    if (strcmp(side, "top") == 0) return 3;
    if (strcmp(side, "center") == 0) return 4;
    return 0;
}

static int np_gui_dock_zone_collect(NpGuiDockHost* dh, int side, int* out_indices) {
    int n = 0;
    for (int i = 0; i < dh->count; ++i) {
        NpGuiDockPane* p = dh->panes[i];
        if (!p->closed && !p->floating && p->side == side) {
            if (out_indices) out_indices[n] = i;
            n++;
        }
    }
    return n;
}

static void np_gui_dock_layout(NpGuiDockHost* dh) {
    if (!dh || !dh->hwnd) return;
    RECT rc;
    GetClientRect(dh->hwnd, &rc);
    int left = rc.left, top = rc.top, right = rc.right, bottom = rc.bottom;
    const int hdr_h = 24;
    const int tab_h = 24;
    const int grip = 5;

    /* First hide closed/floating pane contents (floating panes are parented to float_win) */
    for (int i = 0; i < dh->count; ++i) {
        NpGuiDockPane* p = dh->panes[i];
        if (p->closed) ShowWindow(p->content->hwnd, SW_HIDE);
    }

    /* Layout side zones: 0=left, 1=right, 3=top, 2=bottom */
    static const int order[4] = { 0, 1, 3, 2 };
    for (int oi = 0; oi < 4; ++oi) {
        int s = order[oi];
        NpGuiDockZone* z = &dh->zones[s];
        memset(&z->grip_rc, 0, sizeof(RECT));
        memset(&z->zone_rc, 0, sizeof(RECT));
        int members[NP_MAX_DOCK_PANES];
        int cnt = np_gui_dock_zone_collect(dh, s, members);
        z->tab_count = cnt;
        for (int k = 0; k < cnt; ++k) z->tab_panes[k] = members[k];

        if (cnt == 0) {
            z->active_pane = -1;
            ShowWindow(z->header, SW_HIDE);
            ShowWindow(z->tabbar, SW_HIDE);
            continue;
        }

        /* Ensure active_pane is still one of the docked members */
        int found = 0;
        for (int k = 0; k < cnt; ++k) {
            if (members[k] == z->active_pane) { found = 1; break; }
        }
        if (!found) z->active_pane = members[0];

        int show_tabs = (cnt >= 2) ? 1 : 0;
        int zx = 0, zy = 0, zw = 0, zh = 0;

        if (s == 0) { /* left */
            int w = z->size;
            if (w < 100) w = 100;
            if (right - left > 180 && w > (right - left) - 100) w = (right - left) - 100;
            z->origin = left;
            zx = left; zy = top; zw = w; zh = bottom - top;
            z->grip_rc.left = left + w; z->grip_rc.top = top;
            z->grip_rc.right = left + w + grip; z->grip_rc.bottom = bottom;
            left += w + grip;
        } else if (s == 1) { /* right */
            int w = z->size;
            if (w < 100) w = 100;
            if (right - left > 180 && w > (right - left) - 100) w = (right - left) - 100;
            z->origin = right;
            zx = right - w; zy = top; zw = w; zh = bottom - top;
            z->grip_rc.left = zx - grip; z->grip_rc.top = top;
            z->grip_rc.right = zx; z->grip_rc.bottom = bottom;
            right -= w + grip;
        } else if (s == 3) { /* top */
            int h = z->size;
            if (h < 75) h = 75;
            if (bottom - top > 150 && h > (bottom - top) - 80) h = (bottom - top) - 80;
            z->origin = top;
            zx = left; zy = top; zw = right - left; zh = h;
            z->grip_rc.left = left; z->grip_rc.top = top + h;
            z->grip_rc.right = right; z->grip_rc.bottom = top + h + grip;
            top += h + grip;
        } else { /* bottom */
            int h = z->size;
            if (h < 75) h = 75;
            if (bottom - top > 150 && h > (bottom - top) - 80) h = (bottom - top) - 80;
            z->origin = bottom;
            zx = left; zy = bottom - h; zw = right - left; zh = h;
            z->grip_rc.left = left; z->grip_rc.top = zy - grip;
            z->grip_rc.right = right; z->grip_rc.bottom = zy;
            bottom -= h + grip;
        }

        z->zone_rc.left = zx; z->zone_rc.top = zy;
        z->zone_rc.right = zx + zw; z->zone_rc.bottom = zy + zh;

        SetWindowPos(z->header, NULL, zx, zy, zw, hdr_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        SetWindowPos(z->btn_close, NULL, zw - 22, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        SetWindowPos(z->btn_float, NULL, zw - 44, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        InvalidateRect(z->header, NULL, FALSE);

        int content_h = zh - hdr_h - (show_tabs ? tab_h : 0);
        if (content_h < 20) content_h = 20;

        for (int k = 0; k < cnt; ++k) {
            NpGuiDockPane* p = dh->panes[members[k]];
            /* Always keep every tab's content panel synced to zone bounds so inactive tabs size cleanly */
            SetWindowPos(p->content->hwnd, NULL, zx, zy + hdr_h, zw, content_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            if (members[k] == z->active_pane) {
                int was_vis = IsWindowVisible(p->content->hwnd);
                ShowWindow(p->content->hwnd, SW_SHOW);
                if (!was_vis) {
                    RedrawWindow(p->content->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
                }
            } else {
                ShowWindow(p->content->hwnd, SW_HIDE);
            }
        }

        if (show_tabs) {
            SetWindowPos(z->tabbar, NULL, zx, zy + hdr_h + content_h, zw, tab_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
            InvalidateRect(z->tabbar, NULL, FALSE);
        } else {
            ShowWindow(z->tabbar, SW_HIDE);
        }
    }

    /* Layout center zone (side == 4): tabbed document group if panes exist, else default dh->center */
    int cw = right - left;
    int ch = bottom - top;
    if (cw < 20) cw = 20;
    if (ch < 20) ch = 20;

    NpGuiDockZone* cz = &dh->zones[4];
    cz->zone_rc.left = left; cz->zone_rc.top = top;
    cz->zone_rc.right = left + cw; cz->zone_rc.bottom = top + ch;
    int cmembers[NP_MAX_DOCK_PANES];
    int ccnt = np_gui_dock_zone_collect(dh, 4, cmembers);
    cz->tab_count = ccnt;
    for (int k = 0; k < ccnt; ++k) cz->tab_panes[k] = cmembers[k];

    if (ccnt > 0) {
        int found = 0;
        for (int k = 0; k < ccnt; ++k) {
            if (cmembers[k] == cz->active_pane) { found = 1; break; }
        }
        if (!found) cz->active_pane = cmembers[0];

        if (dh->center) ShowWindow(dh->center->hwnd, SW_HIDE);
        SetWindowPos(cz->tabbar, NULL, left, top, cw, tab_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        SetWindowPos(cz->btn_close, NULL, cw - 22, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        SetWindowPos(cz->btn_float, NULL, cw - 44, 2, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        InvalidateRect(cz->tabbar, NULL, FALSE);

        int doc_h = ch - tab_h;
        if (doc_h < 20) doc_h = 20;
        for (int k = 0; k < ccnt; ++k) {
            NpGuiDockPane* p = dh->panes[cmembers[k]];
            SetWindowPos(p->content->hwnd, NULL, left, top + tab_h, cw, doc_h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            if (cmembers[k] == cz->active_pane) {
                int was_vis = IsWindowVisible(p->content->hwnd);
                ShowWindow(p->content->hwnd, SW_SHOW);
                if (!was_vis) {
                    RedrawWindow(p->content->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
                }
            } else {
                ShowWindow(p->content->hwnd, SW_HIDE);
            }
        }
    } else {
        cz->active_pane = -1;
        ShowWindow(cz->tabbar, SW_HIDE);
        if (dh->center) {
            SetWindowPos(dh->center->hwnd, NULL, left, top, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        }
    }
    /* Repaint thin resize grips without erasing child windows */
    InvalidateRect(dh->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK np_gui_overlay_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockHost* dh = (NpGuiDockHost*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_PAINT && dh) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left, ch = rc.bottom - rc.top;

        HBRUSH bg = CreateSolidBrush(RGB(15, 23, 42));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);

        /* Highlight hovered dock preview zone (or existing tabbed group area) */
        if (dh->hover_side >= 0 && dh->hover_side <= 4) {
            RECT prev = rc;
            int has_existing = (dh->zones[dh->hover_side].tab_count > 0);
            if (has_existing && dh->zones[dh->hover_side].zone_rc.right > dh->zones[dh->hover_side].zone_rc.left) {
                prev = dh->zones[dh->hover_side].zone_rc;
            } else {
                int pw = (cw / 4 > 160) ? cw / 4 : 160;
                int ph = (ch / 4 > 110) ? ch / 4 : 110;
                if (dh->hover_side == 0) prev.right = prev.left + pw;
                else if (dh->hover_side == 1) prev.left = prev.right - pw;
                else if (dh->hover_side == 2) prev.top = prev.bottom - ph;
                else if (dh->hover_side == 3) prev.bottom = prev.top + ph;
                else {
                    prev.left = cw / 5; prev.right = cw - cw / 5;
                    prev.top = ch / 5;  prev.bottom = ch - ch / 5;
                }
            }
            HBRUSH hi = CreateSolidBrush(has_existing ? RGB(99, 102, 241) : RGB(56, 189, 248));
            FillRect(hdc, &prev, hi);
            DeleteObject(hi);
            FrameRect(hdc, &prev, (HBRUSH)GetStockObject(WHITE_BRUSH));
        }

        /* Draw 5 Visual Studio-style dock guide badges: L, R, B, T, C (Tab Center) */
        RECT guides[5] = {
            { 16, ch / 2 - 22, 60, ch / 2 + 22 },
            { cw - 60, ch / 2 - 22, cw - 16, ch / 2 + 22 },
            { cw / 2 - 22, ch - 60, cw / 2 + 22, ch - 16 },
            { cw / 2 - 22, 16, cw / 2 + 22, 60 },
            { cw / 2 - 24, ch / 2 - 22, cw / 2 + 24, ch / 2 + 22 }
        };
        const wchar_t* labels[5] = { L"L", L"R", L"B", L"T", L"TAB" };
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        if (dh->font) SelectObject(hdc, dh->font);
        for (int i = 0; i < 5; ++i) {
            int active = (dh->hover_side == i);
            int tabbing = (dh->zones[i].tab_count > 0);
            COLORREF col = active ? (tabbing ? RGB(79, 70, 229) : RGB(2, 132, 199))
                                  : RGB(30, 64, 175);
            HBRUSH gb = CreateSolidBrush(col);
            FillRect(hdc, &guides[i], gb);
            DeleteObject(gb);
            FrameRect(hdc, &guides[i], (HBRUSH)GetStockObject(WHITE_BRUSH));
            DrawTextW(hdc, labels[i], -1, &guides[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void np_gui_dock_update_overlay(NpGuiDockHost* dh, int show) {
    if (!dh) return;
    if (!show) {
        if (dh->overlay) ShowWindow(dh->overlay, SW_HIDE);
        dh->hover_side = -1;
        return;
    }
    if (!dh->overlay) {
        static int oreg = 0;
        const wchar_t* ocls = L"NewPyGuiDockOverlay";
        if (!oreg) {
            WNDCLASSW wc;
            memset(&wc, 0, sizeof(wc));
            wc.lpfnWndProc = np_gui_overlay_wndproc;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = ocls;
            RegisterClassW(&wc);
            oreg = 1;
        }
        dh->overlay = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            ocls, L"", WS_POPUP, 0, 0, 100, 100,
            dh->root->hwnd, NULL, GetModuleHandleW(NULL), NULL
        );
        SetWindowLongPtrW(dh->overlay, GWLP_USERDATA, (LONG_PTR)dh);
        SetLayeredWindowAttributes(dh->overlay, 0, 150, LWA_ALPHA);
    }
    RECT wrc;
    GetWindowRect(dh->hwnd, &wrc);
    POINT pt;
    GetCursorPos(&pt);
    int new_side = -1;
    if (PtInRect(&wrc, pt)) {
        int lx = pt.x - wrc.left;
        int ly = pt.y - wrc.top;
        int cw = wrc.right - wrc.left;
        int ch = wrc.bottom - wrc.top;

        /* Check center TAB badge first */
        if (lx >= cw / 2 - 32 && lx <= cw / 2 + 32 && ly >= ch / 2 - 30 && ly <= ch / 2 + 30) {
            new_side = 4;
        } else if (lx < 85) {
            new_side = 0;
        } else if (lx > cw - 85) {
            new_side = 1;
        } else if (ly > ch - 80) {
            new_side = 2;
        } else if (ly < 80) {
            new_side = 3;
        } else {
            /* Hovering inside an existing docked side zone allows dropping straight into its tab group */
            POINT lpt = { lx, ly };
            for (int s = 0; s < 4; ++s) {
                if (dh->zones[s].tab_count > 0 && PtInRect(&dh->zones[s].zone_rc, lpt)) {
                    new_side = s;
                    break;
                }
            }
        }
    }
    SetWindowPos(dh->overlay, HWND_TOPMOST, wrc.left, wrc.top,
                 wrc.right - wrc.left, wrc.bottom - wrc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (new_side != dh->hover_side) {
        dh->hover_side = new_side;
        InvalidateRect(dh->overlay, NULL, TRUE);
    }
}

static void np_gui_dock_redock_pane(NpGuiDockPane* p, HWND float_hwnd, int target_side) {
    if (!p || !p->host) return;
    NpGuiDockHost* dh = p->host;
    np_gui_dock_update_overlay(dh, 0);
    if (target_side >= 0 && target_side <= 4) {
        p->side = target_side;
        if (target_side < 4 && dh->zones[target_side].size <= 0) {
            dh->zones[target_side].size = (target_side <= 1) ? 220 : 150;
        }
    }
    SetParent(p->content->hwnd, dh->hwnd);
    p->floating = 0;
    p->float_moving = 0;
    p->float_win = NULL;
    p->closed = 0;
    dh->zones[p->side].active_pane = p->index;
    if (float_hwnd) DestroyWindow(float_hwnd);
    np_gui_dock_layout(dh);
    if (dh->on_tab_change) np_gui_invoke_click_cb((void*)dh->on_tab_change, (int64_t)p->index);
}

static LRESULT CALLBACK np_gui_float_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockPane* p = (NpGuiDockPane*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (p && p->host && p->host->root) {
                return SendMessageW(p->host->root->hwnd, msg, wp, lp);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lp;
            mmi->ptMinTrackSize.x = 180;
            mmi->ptMinTrackSize.y = 140;
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_MAXIMIZE || (wp & 0xFFF0) == SC_MINIMIZE) return 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_NCLBUTTONDBLCLK:
            if (wp == HTCAPTION && p && p->host) {
                np_gui_dock_redock_pane(p, hwnd, -1);
                return 0;
            }
            return 0;
        case WM_MOVING:
            if (p && p->host) {
                p->float_moving = 1;
                np_gui_dock_update_overlay(p->host, 1);
            }
            return TRUE;
        case WM_EXITSIZEMOVE:
            if (p && p->host) {
                int was_moving = p->float_moving;
                int target = p->host->hover_side;
                p->float_moving = 0;
                np_gui_dock_update_overlay(p->host, 0);
                if (was_moving && target >= 0) {
                    np_gui_dock_redock_pane(p, hwnd, target);
                    return 0;
                }
            }
            return 0;
        case WM_SIZE:
            if (p && p->content) {
                MoveWindow(p->content->hwnd, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
            }
            return 0;
        case WM_CLOSE:
            if (p && p->host) {
                np_gui_dock_redock_pane(p, hwnd, -1);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void np_gui_dock_float_pane(NpGuiDockPane* p) {
    if (!p || p->floating) return;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiFloatWin";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_float_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        RegisterClassW(&wc);
        reg = 1;
    }
    wchar_t* wt = np_gui_u8_to_w(p->title ? p->title : "Panel");
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_VISIBLE;
    RECT orig;
    GetWindowRect(p->content->hwnd, &orig);
    int fw_w = (orig.right - orig.left > 200) ? (orig.right - orig.left) : 320;
    int fw_h = (orig.bottom - orig.top > 180) ? (orig.bottom - orig.top + 32) : 320;
    HWND fw = CreateWindowExW(WS_EX_TOOLWINDOW, cls_name, wt, style,
                              orig.left + 12, orig.top + 12, fw_w, fw_h,
                              p->host->root->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    SetWindowLongPtrW(fw, GWLP_USERDATA, (LONG_PTR)p);
    p->float_win = fw;
    p->floating = 1;
    p->closed = 0;
    p->float_moving = 0;
    SetParent(p->content->hwnd, fw);
    ShowWindow(p->content->hwnd, SW_SHOW);
    RECT frc;
    GetClientRect(fw, &frc);
    MoveWindow(p->content->hwnd, 0, 0, frc.right - frc.left, frc.bottom - frc.top, TRUE);
    np_gui_dock_layout(p->host);
}

static LRESULT CALLBACK np_gui_dock_hdr_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockZone* z = (NpGuiDockZone*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    NpGuiDockPane* p = (z && z->active_pane >= 0 && z->active_pane < z->host->count)
                       ? z->host->panes[z->active_pane] : NULL;
    switch (msg) {
        case WM_COMMAND:
            if (p && HIWORD(wp) == BN_CLICKED) {
                int id = LOWORD(wp);
                if (id == 1) { np_gui_dock_float_pane(p); return 0; }
                if (id == 2) { p->closed = 1; np_gui_dock_layout(z->host); return 0; }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (z && p && !p->floating) {
                z->drag_pending = 1;
                z->drag_pane_idx = p->index;
                GetCursorPos(&z->drag_start);
                SetCapture(hwnd);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (z && z->drag_pending && z->drag_pane_idx >= 0 && z->drag_pane_idx < z->host->count) {
                POINT pt;
                GetCursorPos(&pt);
                int dx = pt.x - z->drag_start.x;
                int dy = pt.y - z->drag_start.y;
                if (dx * dx + dy * dy >= 36) {
                    NpGuiDockPane* tp = z->host->panes[z->drag_pane_idx];
                    z->drag_pending = 0;
                    z->drag_pane_idx = -1;
                    ReleaseCapture();
                    np_gui_dock_float_pane(tp);
                    if (tp->float_win) {
                        SetWindowPos(tp->float_win, NULL, pt.x - 100, pt.y - 12, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                        SendMessageW(tp->float_win, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
                    }
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (z && z->drag_pending) {
                z->drag_pending = 0;
                z->drag_pane_idx = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (z && p) {
                z->drag_pending = 0;
                np_gui_dock_float_pane(p);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC paint_dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC hdc = CreateCompatibleDC(paint_dc);
                HBITMAP bmp = CreateCompatibleBitmap(paint_dc, w, h);
                HBITMAP old_bmp = (HBITMAP)SelectObject(hdc, bmp);
                HBRUSH br = CreateSolidBrush(g_np_theme.header_bg);
                FillRect(hdc, &rc, br);
                DeleteObject(br);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, g_np_theme.fg);
                HFONT old_f = (z && z->host && z->host->font) ? (HFONT)SelectObject(hdc, z->host->font) : NULL;
                wchar_t* wt = np_gui_u8_to_w(p && p->title ? p->title : "");
                RECT trc = rc; trc.left += 8; trc.right -= 48;
                DrawTextW(hdc, wt, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                free(wt);
                if (old_f) SelectObject(hdc, old_f);
                BitBlt(paint_dc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
                SelectObject(hdc, old_bmp);
                DeleteObject(bmp);
                DeleteDC(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static int np_gui_dock_hit_tab(NpGuiDockZone* z, int x, int y) {
    POINT pt = { x, y };
    for (int i = 0; i < z->tab_count; ++i) {
        if (PtInRect(&z->tab_rects[i], pt)) return i;
    }
    return -1;
}

static LRESULT CALLBACK np_gui_dock_tabbar_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockZone* z = (NpGuiDockZone*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
            if (z && z->side == 4 && HIWORD(wp) == BN_CLICKED &&
                z->active_pane >= 0 && z->active_pane < z->host->count) {
                NpGuiDockPane* ap = z->host->panes[z->active_pane];
                int id = LOWORD(wp);
                if (id == 1) { np_gui_dock_float_pane(ap); return 0; }
                if (id == 2) { ap->closed = 1; np_gui_dock_layout(z->host); return 0; }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    if (z->active_pane != pi) {
                        z->active_pane = pi;
                        np_gui_dock_layout(z->host);
                        if (z->host->on_tab_change) np_gui_invoke_click_cb((void*)z->host->on_tab_change, (int64_t)pi);
                    }
                    z->drag_pending = 1;
                    z->drag_pane_idx = pi;
                    GetCursorPos(&z->drag_start);
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_MBUTTONDOWN:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    z->host->panes[pi]->closed = 1;
                    np_gui_dock_layout(z->host);
                }
            }
            return 0;
        case WM_RBUTTONUP:
            if (z && z->host) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    int pi = z->tab_panes[hit];
                    POINT pt;
                    GetCursorPos(&pt);
                    np_gui_ctx_show((void*)z->host, hwnd, pt, (int64_t)pi, "");
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (z && z->drag_pending && z->drag_pane_idx >= 0 && z->drag_pane_idx < z->host->count) {
                POINT pt;
                GetCursorPos(&pt);
                int dx = pt.x - z->drag_start.x;
                int dy = pt.y - z->drag_start.y;
                if (dx * dx + dy * dy >= 36) { /* 6px tear-off single tab into floating tool window */
                    NpGuiDockPane* tp = z->host->panes[z->drag_pane_idx];
                    z->drag_pending = 0;
                    z->drag_pane_idx = -1;
                    ReleaseCapture();
                    np_gui_dock_float_pane(tp);
                    if (tp->float_win) {
                        SetWindowPos(tp->float_win, NULL, pt.x - 100, pt.y - 12, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                        SendMessageW(tp->float_win, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
                    }
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (z && z->drag_pending) {
                z->drag_pending = 0;
                z->drag_pane_idx = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (z) {
                int hit = np_gui_dock_hit_tab(z, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    z->drag_pending = 0;
                    np_gui_dock_float_pane(z->host->panes[z->tab_panes[hit]]);
                }
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC paint_dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC hdc = CreateCompatibleDC(paint_dc);
                HBITMAP bmp = CreateCompatibleBitmap(paint_dc, w, h);
                HBITMAP old_bmp = (HBITMAP)SelectObject(hdc, bmp);
                int is_top = (z && z->side == 4);

                HBRUSH bg = CreateSolidBrush(g_np_theme.header_bg);
                FillRect(hdc, &rc, bg);
                DeleteObject(bg);

                /* Subtle separator line along the edge touching content */
                HPEN sep = CreatePen(PS_SOLID, 1, g_np_theme.border);
                HPEN old_pen = (HPEN)SelectObject(hdc, sep);
                int ly = is_top ? (rc.bottom - 1) : 0;
                MoveToEx(hdc, 0, ly, NULL);
                LineTo(hdc, rc.right, ly);
                SelectObject(hdc, old_pen);
                DeleteObject(sep);

                if (z && z->host) {
                    int max_x = is_top ? (rc.right - 48) : (rc.right - 2);
                    int avail = max_x - 2;
                    int x = 2;
                    int avg_w = (z->tab_count > 0) ? (avail / z->tab_count) : 100;
                    if (avg_w < 54) avg_w = 54;
                    if (avg_w > 135) avg_w = 135;

                    SetBkMode(hdc, TRANSPARENT);
                    for (int i = 0; i < z->tab_count; ++i) {
                        int pi = z->tab_panes[i];
                        NpGuiDockPane* p = z->host->panes[pi];
                        int active = (pi == z->active_pane);

                        wchar_t* wt = np_gui_u8_to_w(p && p->title ? p->title : "Tab");
                        SelectObject(hdc, active && z->host->bold_font ? z->host->bold_font : z->host->font);
                        SIZE sz = { 0, 0 };
                        GetTextExtentPoint32W(hdc, wt, (int)wcslen(wt), &sz);
                        int tw = sz.cx + 20;
                        if (tw < 56) tw = 56;
                        if (tw > avg_w) tw = avg_w;
                        if (x + tw > max_x) tw = max_x - x;
                        if (tw < 20) { free(wt); z->tab_rects[i] = (RECT){0,0,0,0}; continue; }

                        RECT trc = { x, is_top ? 2 : 0, x + tw, is_top ? rc.bottom : (rc.bottom - 2) };
                        z->tab_rects[i] = trc;

                        HBRUSH tb = CreateSolidBrush(active ? g_np_theme.tab_active : g_np_theme.tab_inactive);
                        FillRect(hdc, &trc, tb);
                        DeleteObject(tb);

                        /* Accent bar on active tab */
                        if (active) {
                            RECT acc = is_top
                                ? (RECT){ trc.left, trc.top, trc.right, trc.top + 2 }
                                : (RECT){ trc.left, trc.bottom - 2, trc.right, trc.bottom };
                            HBRUSH ab = CreateSolidBrush(g_np_theme.accent);
                            FillRect(hdc, &acc, ab);
                            DeleteObject(ab);
                        }

                        /* Tab border */
                        HPEN bpen = CreatePen(PS_SOLID, 1, g_np_theme.border);
                        HPEN op = (HPEN)SelectObject(hdc, bpen);
                        MoveToEx(hdc, trc.left, trc.top, NULL);
                        LineTo(hdc, trc.left, trc.bottom - 1);
                        MoveToEx(hdc, trc.right - 1, trc.top, NULL);
                        LineTo(hdc, trc.right - 1, trc.bottom - 1);
                        SelectObject(hdc, op);
                        DeleteObject(bpen);

                        SetTextColor(hdc, active ? g_np_theme.fg : g_np_theme.fg_muted);
                        RECT text_rc = trc; text_rc.left += 6; text_rc.right -= 6;
                        DrawTextW(hdc, wt, -1, &text_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        free(wt);
                        x += tw + 2;
                    }
                }
                BitBlt(paint_dc, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
                SelectObject(hdc, old_bmp);
                DeleteObject(bmp);
                DeleteDC(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static int np_gui_dock_hit_grip(NpGuiDockHost* dh, int x, int y) {
    POINT pt = { x, y };
    for (int s = 0; s < 4; ++s) {
        if (dh->zones[s].tab_count > 0 && PtInRect(&dh->zones[s].grip_rc, pt)) {
            return s;
        }
    }
    return -1;
}

static LRESULT CALLBACK np_gui_dockhost_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NpGuiDockHost* dh = (NpGuiDockHost*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            if (dh && dh->root) return SendMessageW(dh->root->hwnd, msg, wp, lp);
            return 0;
        case WM_SETCURSOR:
            if (dh && (HWND)wp == hwnd) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                int hit = np_gui_dock_hit_grip(dh, pt.x, pt.y);
                if (hit >= 0) {
                    int horiz = (hit == 2 || hit == 3);
                    SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(horiz ? 32645 : 32644)));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN:
            if (dh) {
                int hit = np_gui_dock_hit_grip(dh, (short)LOWORD(lp), (short)HIWORD(lp));
                if (hit >= 0) {
                    dh->drag_zone = hit;
                    SetCapture(hwnd);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (dh && dh->drag_zone >= 0 && dh->drag_zone < 4) {
                NpGuiDockZone* z = &dh->zones[dh->drag_zone];
                int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
                if (z->side == 0) z->size = x - z->origin;
                else if (z->side == 1) z->size = z->origin - x;
                else if (z->side == 3) z->size = y - z->origin;
                else z->size = z->origin - y;
                np_gui_dock_layout(dh);
                /* Flush dirty paints synchronously (without RDW_ERASE) to prevent motion-blur smearing */
                RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
            }
            return 0;
        case WM_LBUTTONUP:
            if (dh && dh->drag_zone >= 0) {
                dh->drag_zone = -1;
                ReleaseCapture();
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            /* Because dh->hwnd has WS_CLIPCHILDREN, FillRect paints only the thin resize grips */
            FillRect(hdc, &ps.rcPaint, g_np_theme.br_bg ? g_np_theme.br_bg : (HBRUSH)(COLOR_3DFACE + 1));
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            np_gui_dock_layout(dh);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void* np_gui_dock_new(void* wh, int64_t x, int64_t y, int64_t width, int64_t height) {
    NpGuiWindow* parent = (NpGuiWindow*)wh;
    static int reg = 0;
    const wchar_t* cls_name = L"NewPyGuiDockHost";
    const wchar_t* hcls     = L"NewPyGuiDockHeader";
    const wchar_t* tcls     = L"NewPyGuiDockTabBar";
    if (!reg) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = np_gui_dockhost_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls_name;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
        RegisterClassW(&wc);

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_dock_hdr_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = hcls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);

        memset(&wc, 0, sizeof(wc));
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = np_gui_dock_tabbar_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = tcls;
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        reg = 1;
    }
    NpGuiDockHost* dh = (NpGuiDockHost*)calloc(1, sizeof(NpGuiDockHost));
    dh->root = parent->root ? parent->root : parent;
    dh->font = parent->font;
    LOGFONTW lf;
    if (dh->font && GetObjectW(dh->font, sizeof(lf), &lf)) {
        lf.lfWeight = FW_SEMIBOLD;
        dh->bold_font = CreateFontIndirectW(&lf);
    }
    dh->drag_zone = -1;
    dh->hover_side = -1;
    dh->hwnd = CreateWindowExW(0, cls_name, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                               (int)x, (int)y, (int)width, (int)height,
                               parent->hwnd, NULL, GetModuleHandleW(NULL), NULL);
    SetWindowLongPtrW(dh->hwnd, GWLP_USERDATA, (LONG_PTR)dh);

    /* Initialize the 5 dock zones (0=L, 1=R, 2=B, 3=T, 4=Center) */
    for (int s = 0; s < 5; ++s) {
        NpGuiDockZone* z = &dh->zones[s];
        z->host = dh;
        z->side = s;
        z->size = (s <= 1) ? 220 : 150;
        z->active_pane = -1;
        z->drag_pane_idx = -1;

        if (s < 4) {
            z->header = CreateWindowExW(0, hcls, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                        0, 0, 100, 24, dh->hwnd, NULL, GetModuleHandleW(NULL), NULL);
            SetWindowLongPtrW(z->header, GWLP_USERDATA, (LONG_PTR)z);
            z->btn_float = CreateWindowExW(0, L"BUTTON", L"^", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           56, 2, 20, 20, z->header, (HMENU)1, GetModuleHandleW(NULL), NULL);
            z->btn_close = CreateWindowExW(0, L"BUTTON", L"x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           78, 2, 20, 20, z->header, (HMENU)2, GetModuleHandleW(NULL), NULL);
            SendMessageW(z->btn_float, WM_SETFONT, (WPARAM)dh->font, TRUE);
            SendMessageW(z->btn_close, WM_SETFONT, (WPARAM)dh->font, TRUE);
        }

        z->tabbar = CreateWindowExW(0, tcls, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                    0, 0, 100, 24, dh->hwnd, NULL, GetModuleHandleW(NULL), NULL);
        SetWindowLongPtrW(z->tabbar, GWLP_USERDATA, (LONG_PTR)z);
        if (s == 4) {
            z->btn_float = CreateWindowExW(0, L"BUTTON", L"^", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           56, 2, 20, 20, z->tabbar, (HMENU)1, GetModuleHandleW(NULL), NULL);
            z->btn_close = CreateWindowExW(0, L"BUTTON", L"x", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                           78, 2, 20, 20, z->tabbar, (HMENU)2, GetModuleHandleW(NULL), NULL);
            SendMessageW(z->btn_float, WM_SETFONT, (WPARAM)dh->font, TRUE);
            SendMessageW(z->btn_close, WM_SETFONT, (WPARAM)dh->font, TRUE);
        }
    }

    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = dh->root;
    tmp.hwnd = dh->hwnd;
    tmp.font = dh->font;
    dh->center = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 0, (int)width, (int)height, 1);
    SetWindowLongPtrW(dh->center->hwnd, GWL_STYLE,
                      GetWindowLongPtrW(dh->center->hwnd, GWL_STYLE) | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
    np_gui_dock_layout(dh);
    return dh;
}

void* np_gui_dock_add_pane(void* dhh, const char* title, const char* side, int64_t size) {
    if (!dhh) return NULL;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (dh->count >= NP_MAX_DOCK_PANES) np_throw("GuiError: maximum 24 dock panes per DockHost");

    int s = np_gui_dock_parse_side(side);
    NpGuiDockPane* p = (NpGuiDockPane*)calloc(1, sizeof(NpGuiDockPane));
    p->host = dh;
    p->index = dh->count;
    p->title = _strdup(title ? title : "Pane");
    p->side = s;
    p->size = (int)(size > 0 ? size : ((s <= 1) ? 220 : 150));

    /* Set zone size when first pane is added to that side */
    int existing = np_gui_dock_zone_collect(dh, s, NULL);
    if (existing == 0 && s < 4 && size > 0) {
        dh->zones[s].size = (int)size;
    }

    NpGuiWindow tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.root = dh->root;
    tmp.hwnd = dh->hwnd;
    tmp.font = dh->font;
    p->content = (NpGuiWindow*)np_gui_panel_new(&tmp, 0, 24, 100, 100, 1);
    SetWindowLongPtrW(p->content->hwnd, GWL_STYLE,
                      GetWindowLongPtrW(p->content->hwnd, GWL_STYLE) | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);

    dh->panes[dh->count++] = p;
    /* Keep first pane active if zone already had panes, else activate new pane */
    if (dh->zones[s].active_pane < 0) dh->zones[s].active_pane = p->index;
    np_gui_dock_layout(dh);
    return p->content;
}

void* np_gui_dock_add_tab_pane(void* dhh, int64_t target_idx, const char* title) {
    if (!dhh) return NULL;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    const char* side = "left";
    int64_t sz = 220;
    if (target_idx >= 0 && target_idx < dh->count) {
        int s = dh->panes[target_idx]->side;
        side = (s == 1) ? "right" : (s == 2) ? "bottom" : (s == 3) ? "top" : (s == 4) ? "center" : "left";
        sz = dh->panes[target_idx]->size;
    }
    return np_gui_dock_add_pane(dhh, title, side, sz);
}

void np_gui_dock_tabify(void* dhh, int64_t pane_idx, int64_t target_idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (pane_idx < 0 || pane_idx >= dh->count || target_idx < 0 || target_idx >= dh->count) return;
    if (pane_idx == target_idx) return;
    NpGuiDockPane* p = dh->panes[pane_idx];
    int target_side = dh->panes[target_idx]->side;
    if (p->floating && p->float_win) {
        np_gui_dock_redock_pane(p, p->float_win, target_side);
    } else {
        p->side = target_side;
        p->closed = 0;
        dh->zones[target_side].active_pane = p->index;
        np_gui_dock_layout(dh);
    }
}

void np_gui_dock_select_pane(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    NpGuiDockPane* p = dh->panes[idx];
    p->closed = 0;
    if (p->floating && p->float_win) {
        ShowWindow(p->float_win, SW_SHOW);
        SetForegroundWindow(p->float_win);
    } else {
        dh->zones[p->side].active_pane = p->index;
        np_gui_dock_layout(dh);
        if (dh->on_tab_change) np_gui_invoke_click_cb((void*)dh->on_tab_change, idx);
    }
}

void np_gui_dock_show_pane(void* dhh, int64_t idx) {
    np_gui_dock_select_pane(dhh, idx);
}

void np_gui_dock_close_pane(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    NpGuiDockPane* p = dh->panes[idx];
    if (p->floating && p->float_win) {
        SetParent(p->content->hwnd, dh->hwnd);
        DestroyWindow(p->float_win);
        p->float_win = NULL;
        p->floating = 0;
    }
    p->closed = 1;
    np_gui_dock_layout(dh);
}

void np_gui_dock_float_pane_idx(void* dhh, int64_t idx) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    np_gui_dock_float_pane(dh->panes[idx]);
}

void np_gui_dock_dock_pane(void* dhh, int64_t idx, const char* side) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count) return;
    int s = np_gui_dock_parse_side(side);
    NpGuiDockPane* p = dh->panes[idx];
    if (p->floating && p->float_win) {
        np_gui_dock_redock_pane(p, p->float_win, s);
    } else {
        p->side = s;
        p->closed = 0;
        dh->zones[s].active_pane = p->index;
        np_gui_dock_layout(dh);
    }
}

int64_t np_gui_dock_pane_count(void* dhh) {
    return dhh ? (int64_t)((NpGuiDockHost*)dhh)->count : 0;
}

void np_gui_dock_set_pane_title(void* dhh, int64_t idx, const char* title) {
    if (!dhh) return;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    if (idx < 0 || idx >= dh->count || !dh->panes[idx]) return;
    NpGuiDockPane* p = dh->panes[idx];
    free(p->title);
    p->title = _strdup(title ? title : "");
    if (p->side >= 0 && p->side < 5) {
        NpGuiDockZone* z = &dh->zones[p->side];
        if (z->header && IsWindow(z->header)) {
            InvalidateRect(z->header, NULL, TRUE);
            UpdateWindow(z->header);
        }
        if (z->tabbar && IsWindow(z->tabbar)) {
            InvalidateRect(z->tabbar, NULL, TRUE);
            UpdateWindow(z->tabbar);
        }
    }
    if (p->floating && p->float_win && IsWindow(p->float_win)) {
        wchar_t* wt = np_gui_u8_to_w(p->title);
        SetWindowTextW(p->float_win, wt);
        free(wt);
    }
    InvalidateRect(dh->hwnd, NULL, FALSE);
}

int64_t np_gui_dock_get_zone_size(void* dhh, const char* side) {
    if (!dhh) return 0;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    int s = np_gui_dock_parse_side(side);
    for (int i = 0; i < dh->count; ++i) {
        if (dh->panes[i] && dh->panes[i]->side == s && !dh->panes[i]->closed && !dh->panes[i]->floating) {
            return (int64_t)dh->panes[i]->size;
        }
    }
    return 0;
}

int64_t np_gui_dock_active_pane(void* dhh, const char* side) {
    if (!dhh) return -1;
    NpGuiDockHost* dh = (NpGuiDockHost*)dhh;
    int s = np_gui_dock_parse_side(side);
    return (int64_t)dh->zones[s].active_pane;
}

void np_gui_dock_on_tab_change(void* dhh, void* cb) {
    if (!dhh) return;
    ((NpGuiDockHost*)dhh)->on_tab_change = (NpGuiClickFn)cb;
}

void* np_gui_dock_center(void* dhh) { return dhh ? ((NpGuiDockHost*)dhh)->center : NULL; }
void* np_gui_dock_hwnd(void* dhh)   { return dhh ? (void*)((NpGuiDockHost*)dhh)->hwnd : NULL; }

#else
void* np_gui_dock_new(void* w, int64_t x, int64_t y, int64_t wi, int64_t hi) { (void)w;(void)x;(void)y;(void)wi;(void)hi; return NULL; }
void* np_gui_dock_add_pane(void* d, const char* t, const char* s, int64_t sz) { (void)d;(void)t;(void)s;(void)sz; return NULL; }
void* np_gui_dock_add_tab_pane(void* d, int64_t idx, const char* t) { (void)d;(void)idx;(void)t; return NULL; }
void np_gui_dock_tabify(void* d, int64_t a, int64_t b) { (void)d;(void)a;(void)b; }
void np_gui_dock_select_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_show_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_close_pane(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_float_pane_idx(void* d, int64_t i) { (void)d;(void)i; }
void np_gui_dock_dock_pane(void* d, int64_t i, const char* s) { (void)d;(void)i;(void)s; }
int64_t np_gui_dock_pane_count(void* d) { (void)d; return 0; }
void np_gui_dock_set_pane_title(void* d, int64_t i, const char* t) { (void)d;(void)i;(void)t; }
int64_t np_gui_dock_get_zone_size(void* d, const char* s) { (void)d;(void)s; return 0; }
int64_t np_gui_dock_active_pane(void* d, const char* s) { (void)d;(void)s; return -1; }
void np_gui_dock_on_tab_change(void* d, void* f) { (void)d;(void)f; }
void* np_gui_dock_center(void* d) { (void)d; return NULL; }
void* np_gui_dock_hwnd(void* d) { (void)d; return NULL; }
#endif
