/*
 * Windows screensaver host.
 *
 *   x.scr /s          run full screen (one window per monitor)
 *   x.scr /p <hwnd>   draw into the Control Panel preview
 *   x.scr /c[:hwnd]   settings dialog
 *   x.scr             settings dialog
 *
 * One OpenGL 3.3 core context drives every monitor; each monitor runs its own
 * instance of the artwork (starting on a different curated reference).
 * Settings are shared by all GALLERY screensavers:
 *   HKCU\Software\EUIYUN\Gallery Screensaver  Quality (0 auto, 1 low, 2 medium, 3 high)
 *                                             Cycle   (minutes per variation, 0 = never)
 */
#include "../core/present.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <shellapi.h>

extern const ArtDesc ART;

#ifndef WGL_CONTEXT_MAJOR_VERSION_ARB
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
#endif
typedef HGLRC(WINAPI *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int *);
typedef BOOL(WINAPI *PFN_wglSwapIntervalEXT)(int);
typedef HRESULT(WINAPI *PFN_DwmFlush)(void);

#define MAX_SCREENS 16
#define REG_KEY L"Software\\EUIYUN\\Gallery Screensaver"

typedef struct {
  HWND hwnd;
  HDC dc;
  int win_w, win_h;
  double device_dpr;
  SSTarget target;
  SSInstance inst;
  int live;
} Screen;

static Screen g_screens[MAX_SCREENS];
static int g_nscreens;
static HGLRC g_rc;
static int g_preview;
static volatile int g_quit;
static POINT g_mouse0;
static int g_mouse0_set;
static DWORD g_start_tick;
static HINSTANCE g_inst;

static DWORD g_quality_mode = 0; /* 0 auto */
static DWORD g_cycle_minutes = 4;

/* ───────────────────────────── settings ──────────────────────────────── */
static void load_settings(void) {
  HKEY k;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
  DWORD v, sz = sizeof v, type;
  if (RegQueryValueExW(k, L"Quality", NULL, &type, (BYTE *)&v, &sz) == ERROR_SUCCESS && v <= 3)
    g_quality_mode = v;
  sz = sizeof v;
  if (RegQueryValueExW(k, L"Cycle", NULL, &type, (BYTE *)&v, &sz) == ERROR_SUCCESS && v <= 240)
    g_cycle_minutes = v;
  RegCloseKey(k);
}

static void save_settings(void) {
  HKEY k;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
    return;
  RegSetValueExW(k, L"Quality", 0, REG_DWORD, (const BYTE *)&g_quality_mode, sizeof(DWORD));
  RegSetValueExW(k, L"Cycle", 0, REG_DWORD, (const BYTE *)&g_cycle_minutes, sizeof(DWORD));
  RegCloseKey(k);
}

static wchar_t *widen(const char *utf8) {
  int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
  wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (n > 0 ? n : 1));
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
  else w[0] = 0;
  return w;
}

/* ─────────────────────────────── DPI ─────────────────────────────────── */
static void enable_dpi_awareness(void) {
  HMODULE u = GetModuleHandleW(L"user32.dll");
  typedef BOOL(WINAPI * Ctx)(HANDLE);
  Ctx set_ctx = (Ctx)(void (*)(void))GetProcAddress(u, "SetProcessDpiAwarenessContext");
  if (set_ctx && set_ctx((HANDLE)(intptr_t)-4)) return; /* PER_MONITOR_AWARE_V2 */
  typedef BOOL(WINAPI * Aware)(void);
  Aware aware = (Aware)(void (*)(void))GetProcAddress(u, "SetProcessDPIAware");
  if (aware) aware();
}

static double window_dpr(HWND hwnd) {
  HMODULE u = GetModuleHandleW(L"user32.dll");
  typedef UINT(WINAPI * GetDpi)(HWND);
  GetDpi get = (GetDpi)(void (*)(void))GetProcAddress(u, "GetDpiForWindow");
  UINT dpi = get ? get(hwnd) : 0;
  if (!dpi) {
    HDC dc = GetDC(hwnd);
    dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(hwnd, dc);
  }
  return dpi ? dpi / 96.0 : 1.0;
}

/* ───────────────────────────── window proc ───────────────────────────── */
static void request_quit(void) { g_quit = 1; }

static LRESULT CALLBACK saver_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (g_preview) {
    if (m == WM_DESTROY) request_quit();
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcW(h, m, w, l);
  }
  int armed = GetTickCount() - g_start_tick > 600;
  switch (m) {
  case WM_SETCURSOR:
    SetCursor(NULL);
    return TRUE;
  case WM_MOUSEMOVE: {
    POINT p;
    GetCursorPos(&p);
    if (!g_mouse0_set) { g_mouse0 = p; g_mouse0_set = 1; break; }
    if (abs(p.x - g_mouse0.x) > 8 || abs(p.y - g_mouse0.y) > 8) {
      if (armed) request_quit();
      else g_mouse0 = p;
    }
    break;
  }
  case WM_KEYDOWN: case WM_SYSKEYDOWN:
  case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
  case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
    if (armed) request_quit();
    break;
  case WM_ACTIVATEAPP:
    if (!w && armed) request_quit();
    break;
  case WM_SYSCOMMAND:
    if ((w & 0xFFF0) == SC_SCREENSAVE || (w & 0xFFF0) == SC_CLOSE) return 0;
    break;
  case WM_ERASEBKGND:
    return 1;
  case WM_CLOSE:
  case WM_DESTROY:
    request_quit();
    break;
  }
  return DefWindowProcW(h, m, w, l);
}

/* ─────────────────────────────── OpenGL ──────────────────────────────── */
static int g_pixel_format;

static int setup_pixel_format(HDC dc) {
  PIXELFORMATDESCRIPTOR pfd = {0};
  pfd.nSize = sizeof pfd;
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.iLayerType = PFD_MAIN_PLANE;
  if (!g_pixel_format) g_pixel_format = ChoosePixelFormat(dc, &pfd);
  if (!g_pixel_format) return 0;
  DescribePixelFormat(dc, g_pixel_format, sizeof pfd, &pfd);
  return SetPixelFormat(dc, g_pixel_format, &pfd);
}

static int create_context(HDC dc) {
  HGLRC tmp = wglCreateContext(dc);
  if (!tmp || !wglMakeCurrent(dc, tmp)) return 0;
  PFN_wglCreateContextAttribsARB create_attribs =
      (PFN_wglCreateContextAttribsARB)(void (*)(void))wglGetProcAddress("wglCreateContextAttribsARB");
  if (create_attribs) {
    const int attrs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                         WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
    g_rc = create_attribs(dc, NULL, attrs);
  }
  if (g_rc) {
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(tmp);
    wglMakeCurrent(dc, g_rc);
  } else {
    g_rc = tmp; /* legacy context; usable only if the driver gives 3.3 anyway */
  }
  if (!ssgl_load()) {
    ss_log("OpenGL 3.3 entry points missing");
    return 0;
  }
  return 1;
}

static void set_swap_interval(int n) {
  PFN_wglSwapIntervalEXT f = (PFN_wglSwapIntervalEXT)(void (*)(void))wglGetProcAddress("wglSwapIntervalEXT");
  if (f) f(n);
}

/* ─────────────────────────── screens & quality ───────────────────────── */
static Quality g_quality;

static Quality initial_quality(void) {
  if (g_quality_mode >= 1 && g_quality_mode <= 3) return (Quality)(g_quality_mode - 1);
  if (g_preview) return Q_LOW;
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return si.dwNumberOfProcessors <= 4 ? Q_MEDIUM : Q_HIGH;
}

static void screen_size(Screen *s, int *pw, int *ph, double *dpr) {
  double css_w = s->win_w / s->device_dpr, css_h = s->win_h / s->device_dpr;
  ss_budget(g_quality, css_w, css_h, s->device_dpr, pw, ph, dpr);
}

static void screen_start(Screen *s, int ref, uint32_t seed) {
  if (!wglMakeCurrent(s->dc, g_rc)) { s->live = 0; return; }
  int pw, ph;
  double dpr;
  screen_size(s, &pw, &ph, &dpr);
  ss_target_resize(&s->target, pw, ph);
  ss_target_bind(&s->target);
  ss_inst_start(&s->inst, &ART, pw, ph, dpr, ref, g_quality, seed);
  s->live = 1;
}

static void apply_quality(Quality q) {
  g_quality = q;
  for (int i = 0; i < g_nscreens; i++) {
    Screen *s = &g_screens[i];
    if (!s->live || !wglMakeCurrent(s->dc, g_rc)) continue;
    int pw, ph;
    double dpr;
    screen_size(s, &pw, &ph, &dpr);
    ss_target_resize(&s->target, pw, ph);
    ss_target_bind(&s->target);
    s->inst.ctx.quality = q;
    ss_inst_resize(&s->inst, pw, ph, dpr);
  }
}

typedef struct { RECT r[MAX_SCREENS]; int n; } MonitorList;

static BOOL CALLBACK on_monitor(HMONITOR mon, HDC dc, LPRECT rc, LPARAM data) {
  (void)mon; (void)dc;
  MonitorList *ml = (MonitorList *)data;
  if (ml->n < MAX_SCREENS) ml->r[ml->n++] = *rc;
  return TRUE;
}

static HWND make_window(const wchar_t *cls, HWND parent, RECT r) {
  if (parent)
    return CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                           0, 0, r.right - r.left, r.bottom - r.top, parent, NULL, g_inst, NULL);
  return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls, L"", WS_POPUP | WS_VISIBLE,
                         r.left, r.top, r.right - r.left, r.bottom - r.top, NULL, NULL, g_inst, NULL);
}

/* ─────────────────────────────── run ─────────────────────────────────── */
static int run_saver(HWND preview_parent) {
  g_preview = preview_parent != NULL;
  load_settings();

  WNDCLASSW wc = {0};
  wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = saver_proc;
  wc.hInstance = g_inst;
  wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
  wc.lpszClassName = L"GalleryScreensaver";
  RegisterClassW(&wc);

  MonitorList ml = {0};
  if (g_preview) {
    RECT r;
    GetClientRect(preview_parent, &r);
    ml.r[0] = r;
    ml.n = 1;
  } else {
    EnumDisplayMonitors(NULL, NULL, on_monitor, (LPARAM)&ml);
    if (ml.n == 0) {
      ml.r[0].left = GetSystemMetrics(SM_XVIRTUALSCREEN);
      ml.r[0].top = GetSystemMetrics(SM_YVIRTUALSCREEN);
      ml.r[0].right = ml.r[0].left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
      ml.r[0].bottom = ml.r[0].top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
      ml.n = 1;
    }
  }

  g_start_tick = GetTickCount();
  for (int i = 0; i < ml.n; i++) {
    Screen *s = &g_screens[g_nscreens];
    s->hwnd = make_window(wc.lpszClassName, preview_parent, ml.r[i]);
    if (!s->hwnd) continue;
    s->dc = GetDC(s->hwnd);
    if (!setup_pixel_format(s->dc)) { ReleaseDC(s->hwnd, s->dc); DestroyWindow(s->hwnd); continue; }
    RECT cr;
    GetClientRect(s->hwnd, &cr);
    s->win_w = cr.right > 0 ? cr.right : 1;
    s->win_h = cr.bottom > 0 ? cr.bottom : 1;
    s->device_dpr = g_preview ? 1.0 : window_dpr(s->hwnd);
    g_nscreens++;
  }
  if (g_nscreens == 0 || !create_context(g_screens[0].dc)) return 1;
  if (!g_preview) SetForegroundWindow(g_screens[0].hwnd);

  ss_present_init();
  g_quality = initial_quality();
  set_swap_interval(g_nscreens == 1 ? 1 : 0);
  PFN_DwmFlush dwm_flush = NULL;
  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  if (dwm) dwm_flush = (PFN_DwmFlush)(void (*)(void))GetProcAddress(dwm, "DwmFlush");

  /* The one place entropy is allowed: which reference each monitor starts on. */
  uint32_t entropy = ss_hash32((uint32_t)GetTickCount() ^ (uint32_t)GetCurrentProcessId() * 2654435761u);
  int nrefs = ART.nrefs > 0 ? ART.nrefs : 1;
  int first = (int)(entropy % (uint32_t)nrefs);
  for (int i = 0; i < g_nscreens; i++) screen_start(&g_screens[i], first + i, entropy + i);

  double cycle = g_cycle_minutes * 60.0;
  LARGE_INTEGER freq, last, now;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&last);
  int measured = 0, slow = 0;

  while (!g_quit) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) g_quit = 1;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (g_quit) break;
    if (g_preview && !IsWindow(preview_parent)) break;

    QueryPerformanceCounter(&now);
    double dt = (double)(now.QuadPart - last.QuadPart) / (double)freq.QuadPart;
    last = now;

    /* Adaptive quality, as in the gallery runner: step down when slow. */
    if (g_quality_mode == 0 && ++measured > 45) {
      if (dt > 0.024) slow++;
      else if (slow > 0) slow = slow > 2 ? slow - 2 : 0;
      if (slow >= 150 && g_quality > Q_LOW) {
        apply_quality((Quality)(g_quality - 1));
        measured = 0;
        slow = 0;
      }
    }

    for (int i = 0; i < g_nscreens; i++) {
      Screen *s = &g_screens[i];
      if (!s->live || !wglMakeCurrent(s->dc, g_rc)) continue;
      ss_target_bind(&s->target);
      ss_inst_advance(&s->inst, dt, cycle);
      ss_target_bind(&s->target); /* a cycle may have rebuilt the instance */
      ss_inst_render(&s->inst);
      ss_target_present(&s->target, 0, s->win_w, s->win_h, (float)s->inst.fade);
    }
    for (int i = 0; i < g_nscreens; i++)
      if (g_screens[i].live) SwapBuffers(g_screens[i].dc);
    if (g_nscreens > 1) {
      if (dwm_flush) dwm_flush();
      else Sleep(10);
    }
    if (g_preview) Sleep(1);
  }

  for (int i = 0; i < g_nscreens; i++) {
    Screen *s = &g_screens[i];
    if (s->live && wglMakeCurrent(s->dc, g_rc)) {
      ss_inst_stop(&s->inst);
      ss_target_free(&s->target);
    }
  }
  wglMakeCurrent(NULL, NULL);
  if (g_rc) wglDeleteContext(g_rc);
  for (int i = 0; i < g_nscreens; i++) {
    ReleaseDC(g_screens[i].hwnd, g_screens[i].dc);
    if (IsWindow(g_screens[i].hwnd)) DestroyWindow(g_screens[i].hwnd);
  }
  return 0;
}

/* ─────────────────────────── settings dialog ─────────────────────────── */
enum { ID_QUALITY = 101, ID_CYCLE = 102, ID_OK = IDOK, ID_CANCEL = IDCANCEL, ID_LINK = 103 };
static const DWORD CYCLE_CHOICES[] = {0, 1, 2, 4, 10, 30};
static const wchar_t *CYCLE_LABELS[] = {L"Never (stay on one)", L"Every minute", L"Every 2 minutes",
                                        L"Every 4 minutes", L"Every 10 minutes", L"Every 30 minutes"};
static int g_dlg_done;
static HFONT g_font, g_font_title, g_font_small;

static LRESULT CALLBACK config_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
  case WM_COMMAND:
    if (LOWORD(w) == ID_OK) {
      int q = (int)SendDlgItemMessageW(h, ID_QUALITY, CB_GETCURSEL, 0, 0);
      int c = (int)SendDlgItemMessageW(h, ID_CYCLE, CB_GETCURSEL, 0, 0);
      if (q >= 0) g_quality_mode = (DWORD)q;
      if (c >= 0) g_cycle_minutes = CYCLE_CHOICES[c];
      save_settings();
      DestroyWindow(h);
    } else if (LOWORD(w) == ID_CANCEL) {
      DestroyWindow(h);
    } else if (LOWORD(w) == ID_LINK) {
      wchar_t url[128];
      swprintf(url, 128, L"https://gallery.euiyun.com/art/%hs", ART.id);
      ShellExecuteW(h, L"open", url, NULL, NULL, SW_SHOWNORMAL);
    }
    return 0;
  case WM_CTLCOLORSTATIC: {
    HDC dc = (HDC)w;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetDlgCtrlID((HWND)l) == ID_LINK ? RGB(120, 120, 128) : RGB(30, 30, 34));
    return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
  }
  case WM_CLOSE:
    DestroyWindow(h);
    return 0;
  case WM_DESTROY:
    g_dlg_done = 1;
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

static HWND add_ctl(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y,
                    int w, int h, int id, HFONT font) {
  HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                           (HMENU)(intptr_t)id, g_inst, NULL);
  SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
  return c;
}

static int run_config(HWND owner) {
  load_settings();
  HDC sdc = GetDC(NULL);
  double s = GetDeviceCaps(sdc, LOGPIXELSY) / 96.0;
  ReleaseDC(NULL, sdc);
#define S(v) ((int)((v) * s + 0.5))
  g_font = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  g_font_small = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  g_font_title = CreateFontW(-S(24), 0, 0, 0, FW_LIGHT, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Light");

  WNDCLASSW wc = {0};
  wc.lpfnWndProc = config_proc;
  wc.hInstance = g_inst;
  wc.hCursor = LoadCursor(NULL, IDC_ARROW);
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
  wc.lpszClassName = L"GalleryScreensaverConfig";
  RegisterClassW(&wc);

  int W = S(520), H = S(470);
  RECT wr = {0, 0, W, H};
  DWORD style = WS_CAPTION | WS_SYSMENU | WS_POPUP;
  AdjustWindowRect(&wr, style, FALSE);
  int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
  int x = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;

  wchar_t caption[256];
  wchar_t *title = widen(ART.title), *title_ko = widen(ART.title_ko), *statement = widen(ART.statement);
  swprintf(caption, 256, L"GALLERY %hs · %ls", ART.id, title);
  HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, wc.lpszClassName, caption, style, x, y, ww, wh,
                           owner, NULL, g_inst, NULL);

  wchar_t heading[256];
  swprintf(heading, 256, L"%hs   %ls  ·  %ls", ART.id, title, title_ko);
  int m = S(24), cw = W - 2 * m;
  add_ctl(h, L"STATIC", heading, SS_LEFT | SS_NOPREFIX, m, S(18), cw, S(36), 0, g_font_title);
  add_ctl(h, L"STATIC", statement, SS_LEFT | SS_NOPREFIX, m, S(64), cw, S(220), 0, g_font_small);

  int row = S(300);
  add_ctl(h, L"STATIC", L"Quality", SS_LEFT, m, row + S(4), S(150), S(22), 0, g_font);
  HWND q = add_ctl(h, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, m + S(170), row,
                   cw - S(170), S(200), ID_QUALITY, g_font);
  const wchar_t *ql[] = {L"Automatic", L"Low (lightest)", L"Medium", L"High"};
  for (int i = 0; i < 4; i++) SendMessageW(q, CB_ADDSTRING, 0, (LPARAM)ql[i]);
  SendMessageW(q, CB_SETCURSEL, g_quality_mode, 0);

  row += S(40);
  add_ctl(h, L"STATIC", L"Change variation", SS_LEFT, m, row + S(4), S(160), S(22), 0, g_font);
  HWND c = add_ctl(h, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, m + S(170), row,
                   cw - S(170), S(240), ID_CYCLE, g_font);
  int sel = 3;
  for (int i = 0; i < SS_COUNT(CYCLE_CHOICES); i++) {
    SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)CYCLE_LABELS[i]);
    if (CYCLE_CHOICES[i] == g_cycle_minutes) sel = i;
  }
  SendMessageW(c, CB_SETCURSEL, sel, 0);

  add_ctl(h, L"STATIC", L"© 2026 EUIYUN.  ·  gallery.euiyun.com", SS_LEFT | SS_NOTIFY, m, H - S(44),
          S(260), S(20), ID_LINK, g_font_small);
  add_ctl(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, W - m - S(180), H - S(50), S(86), S(30), ID_OK, g_font);
  add_ctl(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, W - m - S(86), H - S(50), S(86), S(30), ID_CANCEL, g_font);
#undef S

  ShowWindow(h, SW_SHOW);
  if (owner) EnableWindow(owner, FALSE);
  MSG msg;
  while (!g_dlg_done && GetMessageW(&msg, NULL, 0, 0) > 0) {
    if (!IsDialogMessageW(h, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
  free(title); free(title_ko); free(statement);
  return 0;
}

/* ─────────────────────────────── entry ───────────────────────────────── */
static HWND parse_hwnd(const char *s) {
  while (*s == ' ' || *s == ':') s++;
  return (HWND)(uintptr_t)_strtoui64(s, NULL, 10);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
  (void)prev; (void)show;
  g_inst = inst;
  const char *s = cmd ? cmd : "";
  while (*s == ' ' || *s == '"') s++;
  char mode = 'c';
  HWND hwnd = NULL;
  if (*s == '/' || *s == '-') {
    mode = (char)(s[1] | 0x20);
    hwnd = parse_hwnd(s + 2);
  }
  if (mode == 'p' || mode == 'l') {
    if (!hwnd) return 0;
    return run_saver(hwnd);
  }
  if (mode == 's') {
    enable_dpi_awareness();
    char name[64];
    snprintf(name, sizeof name, "Local\\GalleryScreensaver%s", ART.id);
    HANDLE mutex = CreateMutexA(NULL, TRUE, name);
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    int r = run_saver(NULL);
    if (mutex) CloseHandle(mutex);
    return r;
  }
  enable_dpi_awareness();
  return run_config(hwnd);
}
