// ddraw.dll de remplacement pour "Graines de Genie CE2" (TLC-Edusoft, 2000).
//
// Le jeu dessine le jardin dans une surface hors ecran, puis la copie sur la surface primaire
// a travers un clipper attache a la fenetre du jardin. La barre du bas est en GDI pur.
// Cette DLL garde donc toutes les surfaces en memoire (DIB 16 bits 565) et envoie la copie
// "vers l'ecran" directement dans la fenetre du clipper, sans jamais toucher au reste.
//
// Reglages : correctif.ini, a cote de la DLL.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static HMODULE g_module;
static char g_dir[MAX_PATH];
static char g_ini[MAX_PATH];
static bool g_debug;
static CRITICAL_SECTION g_cs;
static HWND g_main;
static int g_width = 800, g_height = 600;

struct Guard { Guard() { EnterCriticalSection(&g_cs); } ~Guard() { LeaveCriticalSection(&g_cs); } };

static void Log(const char *fmt, ...) {
    if (!g_debug) return;
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%scorrectif.log", g_dir);
    Guard g;
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%lu [%lu] ", GetTickCount(), GetCurrentThreadId());
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// ---- mesures de fluidite, ecrites chaque seconde dans le journal
static double Ms() {
    static LARGE_INTEGER f; LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}
struct Stat { int n; double sum, max; void Add(double v) { n++; sum += v; if (v > max) max = v; } double Avg() { return n ? sum / n : 0; } };
static struct { double since, lastFrame, tick; int over25, moves, msgs; Stat gap, draw, blit, sleep; } g_perf;

static void PerfFrame(double start) {
    double now = Ms();
    g_perf.blit.Add(now - start);
    if (g_perf.tick) g_perf.draw.Add(start - g_perf.tick);
    g_perf.tick = 0;
    if (g_perf.lastFrame) { double d = now - g_perf.lastFrame; g_perf.gap.Add(d); if (d > 25) g_perf.over25++; }
    if (now - g_perf.since > 1000) {
        double ls = Ms();
        Log("images=%d ecart moy=%.1f max=%.1f (>25ms: %d) calcul moy=%.1f max=%.1f copie moy=%.1f max=%.1f pause n=%d moy=%.1f max=%.1f messages=%d souris=%d",
            g_perf.gap.n, g_perf.gap.Avg(), g_perf.gap.max, g_perf.over25, g_perf.draw.Avg(), g_perf.draw.max, g_perf.blit.Avg(), g_perf.blit.max,
            g_perf.sleep.n, g_perf.sleep.Avg(), g_perf.sleep.max, g_perf.msgs, g_perf.moves);
        memset(&g_perf, 0, sizeof g_perf);
        g_perf.since = now; now += Ms() - ls;
    }
    g_perf.lastFrame = now;
}

static HRESULT Unsupported(const char *what) { Log("NON GERE : %s", what); return DDERR_UNSUPPORTED; }

static void FillPixelFormat(DDPIXELFORMAT *pf) {
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    pf->dwFlags = DDPF_RGB;
    pf->dwRGBBitCount = 16;
    pf->dwRBitMask = 0xF800; pf->dwGBitMask = 0x07E0; pf->dwBBitMask = 0x001F;
}

// ---------------------------------------------------------------- fenetre et polices

struct MonitorPick { bool smallest; RECT work; long long area; bool found; };

static BOOL CALLBACK PickMonitor(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    MonitorPick *p = (MonitorPick *)lp;
    MONITORINFO mi; mi.cbSize = sizeof mi;
    if (!GetMonitorInfoA(m, &mi)) return TRUE;
    long long a = (long long)(mi.rcMonitor.right - mi.rcMonitor.left) * (mi.rcMonitor.bottom - mi.rcMonitor.top);
    bool take = p->smallest ? (!p->found || a < p->area) : (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if (take) { p->work = mi.rcWork; p->area = a; p->found = true; }
    return TRUE;
}

static void PlaceMainWindow() {
    if (!g_main) return;
    char screen[32];
    GetPrivateProfileStringA("affichage", "ecran", "petit", screen, sizeof screen, g_ini);
    MonitorPick p; memset(&p, 0, sizeof p);
    p.smallest = lstrcmpiA(screen, "principal") != 0;
    EnumDisplayMonitors(NULL, NULL, PickMonitor, (LPARAM)&p);

    LONG style = GetWindowLongA(g_main, GWL_STYLE);
    LONG ex = GetWindowLongA(g_main, GWL_EXSTYLE);
    Log("fenetre principale %p style=%08lx ex=%08lx", g_main, style, ex);
    style = (style & ~(WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE)) | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    ex &= ~WS_EX_TOPMOST;
    SetWindowLongA(g_main, GWL_STYLE, style);

    RECT r = { 0, 0, g_width, g_height };
    AdjustWindowRectEx(&r, style, GetMenu(g_main) != NULL, ex);
    int w = r.right - r.left, h = r.bottom - r.top;
    int x = 0, y = 0;
    if (p.found) {
        x = p.work.left + (p.work.right - p.work.left - w) / 2;
        y = p.work.top + (p.work.bottom - p.work.top - h) / 2;
    }
    SetWindowPos(g_main, HWND_NOTOPMOST, x, y, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE);
    Log("fenetre placee en %d,%d (%dx%d)", x, y, w, h);
}

static void LoadGameFonts() {
    char pattern[MAX_PATH + 16], file[MAX_PATH * 2];
    snprintf(pattern, sizeof pattern, "%sFont\\*.ttf", g_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        snprintf(file, sizeof file, "%sFont\\%s", g_dir, fd.cFileName);
        int n = AddFontResourceExA(file, FR_PRIVATE, NULL);
        Log("police %s : %d", fd.cFileName, n);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// ---------------------------------------------------------------- clipper

class Clipper final : public IDirectDrawClipper {
    LONG refs;
public:
    HWND hwnd;
    RGNDATA *list;
    Clipper() : refs(1), hwnd(NULL), list(NULL) {}
    ~Clipper() { free(list); }

    HRESULT WINAPI QueryInterface(REFIID, void **o) { if (o) *o = NULL; return E_NOINTERFACE; }
    ULONG WINAPI AddRef() { return InterlockedIncrement(&refs); }
    ULONG WINAPI Release() { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }
    HRESULT WINAPI GetClipList(LPRECT, LPRGNDATA, LPDWORD) { return Unsupported("Clipper::GetClipList"); }
    HRESULT WINAPI GetHWnd(HWND *h) { if (!h) return DDERR_INVALIDPARAMS; *h = hwnd; return DD_OK; }
    HRESULT WINAPI Initialize(LPDIRECTDRAW, DWORD) { return DDERR_ALREADYINITIALIZED; }
    HRESULT WINAPI IsClipListChanged(BOOL *b) { if (!b) return DDERR_INVALIDPARAMS; *b = FALSE; return DD_OK; }
    HRESULT WINAPI SetClipList(LPRGNDATA d, DWORD) {
        Guard g;
        free(list); list = NULL;
        if (d) {
            size_t n = sizeof(RGNDATAHEADER) + d->rdh.nCount * sizeof(RECT);
            list = (RGNDATA *)malloc(n);
            if (!list) return DDERR_OUTOFMEMORY;
            memcpy(list, d, n);
        }
        return DD_OK;
    }
    HRESULT WINAPI SetHWnd(DWORD, HWND h) { hwnd = h; Log("clipper -> fenetre %p", h); return DD_OK; }
};

// ---------------------------------------------------------------- surface

struct Dib565 { BITMAPINFOHEADER h; DWORD masks[3]; };

class Surface final : public IDirectDrawSurface {
    LONG refs;
    HBITMAP bmp, oldBmp;
    HDC dc; int dcUsers;
    BYTE *bits;
    DDCOLORKEY srcKey, dstKey; bool hasSrcKey, hasDstKey;
    Clipper *clip;
public:
    int w, h, pitch;
    bool primary;
    DWORD caps;

    Surface(int w_, int h_, bool prim, DWORD caps_)
        : refs(1), bmp(NULL), oldBmp(NULL), dc(NULL), dcUsers(0), bits(NULL),
          hasSrcKey(false), hasDstKey(false), clip(NULL),
          w(w_), h(h_), pitch(((w_ * 2) + 3) & ~3), primary(prim), caps(caps_) {}

    bool Alloc() {
        Dib565 b; memset(&b, 0, sizeof b);
        b.h.biSize = sizeof b.h; b.h.biWidth = w; b.h.biHeight = -h;
        b.h.biPlanes = 1; b.h.biBitCount = 16; b.h.biCompression = BI_BITFIELDS;
        b.masks[0] = 0xF800; b.masks[1] = 0x07E0; b.masks[2] = 0x001F;
        bmp = CreateDIBSection(NULL, (BITMAPINFO *)&b, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        return bmp != NULL;
    }
    ~Surface() {
        if (dc) { SelectObject(dc, oldBmp); DeleteDC(dc); }
        if (bmp) DeleteObject(bmp);
        if (clip) clip->Release();
    }

    HDC AcquireDC() {
        Guard g;
        if (!dcUsers) {
            dc = CreateCompatibleDC(NULL);
            if (!dc) return NULL;
            oldBmp = (HBITMAP)SelectObject(dc, bmp);
        }
        dcUsers++;
        return dc;
    }
    void DropDC() {
        Guard g;
        if (!dcUsers || --dcUsers) return;
        SelectObject(dc, oldBmp); DeleteDC(dc); dc = NULL;
    }

    WORD *Row(int y) { return (WORD *)(bits + y * pitch); }

    void Fill(RECT r, WORD c) {
        for (int y = r.top; y < r.bottom; y++) { WORD *d = Row(y); for (int x = r.left; x < r.right; x++) d[x] = c; }
    }

    // Copie src[s] vers this[d], limitee a c (deja inclus dans la surface).
    void Copy(Surface *src, const RECT &s, const RECT &d, RECT c, bool key) {
        int sw = s.right - s.left, sh = s.bottom - s.top, dw = d.right - d.left, dh = d.bottom - d.top;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
        WORD k = (WORD)src->srcKey.dwColorSpaceLowValue;
        if (key && !src->hasSrcKey) key = false;

        if (sw == dw && sh == dh) {
            int ox = s.left - d.left, oy = s.top - d.top;
            if (c.left + ox < 0) c.left = -ox;
            if (c.top + oy < 0) c.top = -oy;
            if (c.right + ox > src->w) c.right = src->w - ox;
            if (c.bottom + oy > src->h) c.bottom = src->h - oy;
            int n = c.right - c.left, rows = c.bottom - c.top;
            if (n <= 0 || rows <= 0) return;
            bool up = src == this && oy < 0;            // recouvrement : partir du bas
            for (int i = 0; i < rows; i++) {
                int y = up ? c.bottom - 1 - i : c.top + i;
                WORD *dp = Row(y) + c.left, *sp = src->Row(y + oy) + c.left + ox;
                if (!key) memmove(dp, sp, n * 2);
                else if (src == this && oy == 0 && ox < 0) { for (int x = n - 1; x >= 0; x--) if (sp[x] != k) dp[x] = sp[x]; }
                else for (int x = 0; x < n; x++) if (sp[x] != k) dp[x] = sp[x];
            }
            return;
        }
        for (int y = c.top; y < c.bottom; y++) {
            int sy = s.top + (int)((long long)(y - d.top) * sh / dh);
            if (sy < 0 || sy >= src->h) continue;
            WORD *dp = Row(y), *sp = src->Row(sy);
            for (int x = c.left; x < c.right; x++) {
                int sx = s.left + (int)((long long)(x - d.left) * sw / dw);
                if (sx < 0 || sx >= src->w) continue;
                WORD v = sp[sx];
                if (!key || v != k) dp[x] = v;
            }
        }
    }

    // Copie "vers l'ecran" : directement dans la fenetre du clipper.
    HRESULT Present(Surface *src, const RECT &s, const RECT &screen) {
        HWND hw = clip ? clip->hwnd : NULL;
        if (!hw) { Log("copie ecran sans fenetre de clipper"); return DD_OK; }
        if (!IsWindowVisible(hw)) return DD_OK;
        double t0 = g_debug ? Ms() : 0;
        POINT o = { screen.left, screen.top };
        ScreenToClient(hw, &o);
        HDC win = GetDCEx(hw, NULL, DCX_CACHE | DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN);
        if (!win) return DD_OK;
        HDC mem = src->AcquireDC();
        if (mem) {
            int sw = s.right - s.left, sh = s.bottom - s.top;
            int dw = screen.right - screen.left, dh = screen.bottom - screen.top;
            if (sw == dw && sh == dh) BitBlt(win, o.x, o.y, dw, dh, mem, s.left, s.top, SRCCOPY);
            else { SetStretchBltMode(win, COLORONCOLOR); StretchBlt(win, o.x, o.y, dw, dh, mem, s.left, s.top, sw, sh, SRCCOPY); }
            src->DropDC();
        }
        ::ReleaseDC(hw, win);
        if (g_debug) PerfFrame(t0);
        return DD_OK;
    }

    HRESULT WINAPI QueryInterface(REFIID iid, void **o) {
        if (!o) return DDERR_INVALIDPARAMS;
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectDrawSurface)) { AddRef(); *o = this; return S_OK; }
        *o = NULL; Log("Surface::QueryInterface inconnu"); return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() { return InterlockedIncrement(&refs); }
    ULONG WINAPI Release() { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }

    HRESULT WINAPI Blt(LPRECT dr, LPDIRECTDRAWSURFACE srcI, LPRECT sr, DWORD flags, LPDDBLTFX fx) {
        Surface *src = static_cast<Surface *>(srcI);
        RECT full = { 0, 0, w, h };
        RECT d = dr ? *dr : full;
        if (flags & ~(DDBLT_WAIT | DDBLT_ASYNC | DDBLT_COLORFILL | DDBLT_KEYSRC)) Log("Blt drapeaux %08lx", flags);
        if (primary) {
            if (!src) { Log("Blt remplissage de l'ecran ignore"); return DD_OK; }
            RECT sf = { 0, 0, src->w, src->h };
            return Present(src, sr ? *sr : sf, d);
        }
        RECT c;
        if (!IntersectRect(&c, &d, &full)) return DD_OK;
        GdiFlush();
        DWORD n = 1; const RECT *zones = &full;
        if (clip && clip->list) { n = clip->list->rdh.nCount; zones = (const RECT *)clip->list->Buffer; }
        for (DWORD i = 0; i < n; i++) {
            RECT z;
            if (!IntersectRect(&z, &c, &zones[i])) continue;
            if (flags & DDBLT_COLORFILL) { if (fx) Fill(z, (WORD)fx->dwFillColor); }
            else if (src) {
                RECT sf = { 0, 0, src->w, src->h };
                Copy(src, sr ? *sr : sf, d, z, (flags & DDBLT_KEYSRC) != 0);
            }
        }
        return DD_OK;
    }
    HRESULT WINAPI BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE srcI, LPRECT sr, DWORD flags) {
        Surface *src = static_cast<Surface *>(srcI);
        if (!src) return DDERR_INVALIDPARAMS;
        RECT s = { 0, 0, src->w, src->h };
        if (sr) s = *sr;
        RECT d = { (LONG)x, (LONG)y, (LONG)x + s.right - s.left, (LONG)y + s.bottom - s.top };
        return Blt(&d, srcI, &s, (flags & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0, NULL);
    }
    HRESULT WINAPI GetDC(HDC *o) {
        if (!o) return DDERR_INVALIDPARAMS;
        *o = AcquireDC();
        return *o ? DD_OK : DDERR_GENERIC;
    }
    HRESULT WINAPI ReleaseDC(HDC) { GdiFlush(); DropDC(); return DD_OK; }

    void Describe(LPDDSURFACEDESC sd) {
        DWORD size = sd->dwSize;
        if (size < sizeof *sd) size = sizeof *sd;
        memset(sd, 0, sizeof *sd);
        sd->dwSize = size;
        sd->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        sd->dwWidth = w; sd->dwHeight = h; sd->lPitch = pitch;
        sd->ddsCaps.dwCaps = caps;
        FillPixelFormat(&sd->ddpfPixelFormat);
        if (hasSrcKey) { sd->dwFlags |= DDSD_CKSRCBLT; sd->ddckCKSrcBlt = srcKey; }
    }
    HRESULT WINAPI GetSurfaceDesc(LPDDSURFACEDESC sd) { if (!sd) return DDERR_INVALIDPARAMS; Describe(sd); return DD_OK; }
    HRESULT WINAPI Lock(LPRECT r, LPDDSURFACEDESC sd, DWORD, HANDLE) {
        if (!sd) return DDERR_INVALIDPARAMS;
        GdiFlush();
        Describe(sd);
        sd->dwFlags |= DDSD_LPSURFACE;
        sd->lpSurface = bits + (r ? r->top * pitch + r->left * 2 : 0);
        return DD_OK;
    }
    HRESULT WINAPI Unlock(LPVOID) { return DD_OK; }
    HRESULT WINAPI GetPixelFormat(LPDDPIXELFORMAT pf) { if (!pf) return DDERR_INVALIDPARAMS; FillPixelFormat(pf); return DD_OK; }
    HRESULT WINAPI GetCaps(LPDDSCAPS c) { if (!c) return DDERR_INVALIDPARAMS; c->dwCaps = caps; return DD_OK; }
    HRESULT WINAPI SetColorKey(DWORD f, LPDDCOLORKEY k) {
        if (f & DDCKEY_SRCBLT) { hasSrcKey = k != NULL; if (k) srcKey = *k; }
        if (f & DDCKEY_DESTBLT) { hasDstKey = k != NULL; if (k) dstKey = *k; }
        return DD_OK;
    }
    HRESULT WINAPI GetColorKey(DWORD f, LPDDCOLORKEY k) {
        if (!k) return DDERR_INVALIDPARAMS;
        if ((f & DDCKEY_SRCBLT) && hasSrcKey) { *k = srcKey; return DD_OK; }
        if ((f & DDCKEY_DESTBLT) && hasDstKey) { *k = dstKey; return DD_OK; }
        return DDERR_NOCOLORKEY;
    }
    HRESULT WINAPI SetClipper(LPDIRECTDRAWCLIPPER c) {
        Guard g;
        if (c) c->AddRef();
        if (clip) clip->Release();
        clip = static_cast<Clipper *>(c);
        return DD_OK;
    }
    HRESULT WINAPI GetClipper(LPDIRECTDRAWCLIPPER *c) {
        if (!c) return DDERR_INVALIDPARAMS;
        *c = clip; if (!clip) return DDERR_NOCLIPPERATTACHED;
        clip->AddRef(); return DD_OK;
    }
    HRESULT WINAPI IsLost() { return DD_OK; }
    HRESULT WINAPI Restore() { return DD_OK; }
    HRESULT WINAPI GetBltStatus(DWORD) { return DD_OK; }
    HRESULT WINAPI GetFlipStatus(DWORD) { return DD_OK; }
    HRESULT WINAPI Flip(LPDIRECTDRAWSURFACE, DWORD) { return Unsupported("Surface::Flip"); }
    HRESULT WINAPI SetPalette(LPDIRECTDRAWPALETTE) { return Unsupported("Surface::SetPalette"); }
    HRESULT WINAPI GetPalette(LPDIRECTDRAWPALETTE *) { return DDERR_NOPALETTEATTACHED; }
    HRESULT WINAPI Initialize(LPDIRECTDRAW, LPDDSURFACEDESC) { return DDERR_ALREADYINITIALIZED; }
    HRESULT WINAPI AddAttachedSurface(LPDIRECTDRAWSURFACE) { return Unsupported("AddAttachedSurface"); }
    HRESULT WINAPI AddOverlayDirtyRect(LPRECT) { return Unsupported("AddOverlayDirtyRect"); }
    HRESULT WINAPI BltBatch(LPDDBLTBATCH, DWORD, DWORD) { return Unsupported("BltBatch"); }
    HRESULT WINAPI DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE) { return Unsupported("DeleteAttachedSurface"); }
    HRESULT WINAPI EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK) { return DD_OK; }
    HRESULT WINAPI EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) { return Unsupported("EnumOverlayZOrders"); }
    HRESULT WINAPI GetAttachedSurface(LPDDSCAPS, LPDIRECTDRAWSURFACE *) { return DDERR_NOTFOUND; }
    HRESULT WINAPI GetOverlayPosition(LPLONG, LPLONG) { return Unsupported("GetOverlayPosition"); }
    HRESULT WINAPI SetOverlayPosition(LONG, LONG) { return Unsupported("SetOverlayPosition"); }
    HRESULT WINAPI UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) { return Unsupported("UpdateOverlay"); }
    HRESULT WINAPI UpdateOverlayDisplay(DWORD) { return Unsupported("UpdateOverlayDisplay"); }
    HRESULT WINAPI UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE) { return Unsupported("UpdateOverlayZOrder"); }
};

// ---------------------------------------------------------------- DirectDraw

class Draw final : public IDirectDraw {
    LONG refs;
public:
    Draw() : refs(1) {}
    HRESULT WINAPI QueryInterface(REFIID iid, void **o) {
        if (!o) return DDERR_INVALIDPARAMS;
        if (IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, IID_IDirectDraw)) { AddRef(); *o = this; return S_OK; }
        *o = NULL; Log("DirectDraw::QueryInterface inconnu"); return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() { return InterlockedIncrement(&refs); }
    ULONG WINAPI Release() { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return r; }

    HRESULT WINAPI CreateClipper(DWORD, LPDIRECTDRAWCLIPPER *o, IUnknown *) {
        if (!o) return DDERR_INVALIDPARAMS;
        *o = new Clipper; return DD_OK;
    }
    HRESULT WINAPI CreateSurface(LPDDSURFACEDESC sd, LPDIRECTDRAWSURFACE *o, IUnknown *) {
        if (!sd || !o) return DDERR_INVALIDPARAMS;
        *o = NULL;
        bool prim = (sd->dwFlags & DDSD_CAPS) && (sd->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE);
        int w = prim ? g_width : (int)sd->dwWidth, h = prim ? g_height : (int)sd->dwHeight;
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384) { Log("CreateSurface %dx%d refuse", w, h); return DDERR_INVALIDPARAMS; }
        Surface *s = new Surface(w, h, prim, sd->ddsCaps.dwCaps);
        if (!s->Alloc()) { Log("CreateSurface %dx%d : plus de memoire", w, h); delete s; return DDERR_OUTOFMEMORY; }
        *o = s;
        return DD_OK;
    }
    HRESULT WINAPI SetCooperativeLevel(HWND hw, DWORD f) { Log("SetCooperativeLevel %p %08lx", hw, f); if (hw) g_main = hw; return DD_OK; }
    HRESULT WINAPI SetDisplayMode(DWORD w, DWORD h, DWORD bpp) {
        Log("SetDisplayMode %lux%lux%lu", w, h, bpp);
        if (bpp != 16) return DDERR_UNSUPPORTEDMODE;
        g_width = w; g_height = h;
        PlaceMainWindow();
        return DD_OK;
    }
    HRESULT WINAPI RestoreDisplayMode() { return DD_OK; }
    HRESULT WINAPI GetDisplayMode(LPDDSURFACEDESC sd) {
        if (!sd) return DDERR_INVALIDPARAMS;
        memset(sd, 0, sizeof *sd); sd->dwSize = sizeof *sd;
        sd->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        sd->dwWidth = g_width; sd->dwHeight = g_height; sd->lPitch = g_width * 2; sd->dwRefreshRate = 60;
        FillPixelFormat(&sd->ddpfPixelFormat);
        return DD_OK;
    }
    HRESULT WINAPI GetCaps(LPDDCAPS a, LPDDCAPS b) {
        LPDDCAPS c[2] = { a, b };
        for (int i = 0; i < 2; i++) if (c[i]) {
            DWORD n = c[i]->dwSize; memset(c[i], 0, n); c[i]->dwSize = n;
            c[i]->dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_GDI;
            c[i]->dwCKeyCaps = DDCKEYCAPS_SRCBLT;
        }
        return DD_OK;
    }
    HRESULT WINAPI WaitForVerticalBlank(DWORD, HANDLE) { Sleep(1); return DD_OK; }
    HRESULT WINAPI GetVerticalBlankStatus(LPBOOL b) { if (b) *b = TRUE; return DD_OK; }
    HRESULT WINAPI GetMonitorFrequency(LPDWORD f) { if (f) *f = 60; return DD_OK; }
    HRESULT WINAPI GetScanLine(LPDWORD l) { if (l) *l = 0; return DD_OK; }
    HRESULT WINAPI Compact() { return DD_OK; }
    HRESULT WINAPI FlipToGDISurface() { return DD_OK; }
    HRESULT WINAPI Initialize(GUID *) { return DDERR_ALREADYINITIALIZED; }
    HRESULT WINAPI CreatePalette(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE *, IUnknown *) { return Unsupported("CreatePalette"); }
    HRESULT WINAPI DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE *) { return Unsupported("DuplicateSurface"); }
    HRESULT WINAPI EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) { return Unsupported("EnumDisplayModes"); }
    HRESULT WINAPI EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) { return Unsupported("EnumSurfaces"); }
    HRESULT WINAPI GetFourCCCodes(LPDWORD n, LPDWORD) { if (n) *n = 0; return DD_OK; }
    HRESULT WINAPI GetGDISurface(LPDIRECTDRAWSURFACE *) { return Unsupported("GetGDISurface"); }
};

// ---------------------------------------------------------------- interceptions

static bool PatchImport(HMODULE mod, const char *dll, const char *name, void *repl, void **orig) {
    BYTE *b = (BYTE *)mod;
    if (!mod) return false;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!rva) return false;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + rva); d->Name; d++) {
        if (lstrcmpiA((char *)(b + d->Name), dll) || !d->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA *n = (IMAGE_THUNK_DATA *)(b + d->OriginalFirstThunk), *f = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; n->u1.AddressOfData; n++, f++) {
            if (IMAGE_SNAP_BY_ORDINAL(n->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + n->u1.AddressOfData))->Name, name)) continue;
            DWORD old;
            if (orig && !*orig) *orig = (void *)f->u1.Function;
            VirtualProtect(&f->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            f->u1.Function = (DWORD_PTR)repl;
            VirtualProtect(&f->u1.Function, sizeof(void *), old, &old);
            return true;
        }
    }
    return false;
}

// Les boucles du jeu tournent a vide sans jamais rendre la main : petite pause quand il n'y a rien a lire.
static int g_idleSleep = 1;

static BOOL WINAPI My_PeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT f) {
    BOOL r = PeekMessageA(m, h, a, b, f);
    if (r && g_debug) { g_perf.msgs++; if (m->message == WM_MOUSEMOVE) g_perf.moves++; }
    // MFC verifie deux fois que la file est vide avant de redessiner : dormir des la premiere fois laisse
    // le temps a un mouvement de souris d'arriver, et l'image est sautee. On ne dort donc qu'a la seconde.
    static int empty;
    if (r) empty = 0;
    else if (g_idleSleep && ++empty >= 2) {
        double t0 = g_debug ? Ms() : 0;
        Sleep(g_idleSleep);
        if (g_debug) g_perf.sleep.Add(Ms() - t0);
    }
    return r;
}

// Le jeu cree ses images de fond en 16 bits (CreateBitmapIndirect) puis les selectionne dans un DC
// compatible avec l'ecran. Sur un ecran 32 bits Windows refuse : le fond n'est jamais enregistre ni
// efface, d'ou les elements empiles et la couleur de fond absente. Une section DIB, elle, est acceptee.
static HBITMAP WINAPI My_CreateBitmapIndirect(const BITMAP *b) {
    HDC screen = GetDC(NULL);
    int depth = GetDeviceCaps(screen, BITSPIXEL);
    ReleaseDC(NULL, screen);
    if (!b || b->bmBits || b->bmPlanes != 1 || b->bmBitsPixel == 1 || b->bmBitsPixel == depth) return CreateBitmapIndirect(b);
    struct { BITMAPINFOHEADER h; DWORD mask[3]; } bi;
    ZeroMemory(&bi, sizeof bi);
    bi.h.biSize = sizeof bi.h; bi.h.biWidth = b->bmWidth; bi.h.biHeight = -b->bmHeight;
    bi.h.biPlanes = 1; bi.h.biBitCount = 16; bi.h.biCompression = BI_BITFIELDS;
    bi.mask[0] = 0xF800; bi.mask[1] = 0x07E0; bi.mask[2] = 0x001F;
    void *bits = NULL;
    HBITMAP r = CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    Log("image %ldx%ld %d bits rendue compatible : %p", b->bmWidth, b->bmHeight, b->bmBitsPixel, r);
    return r ? r : CreateBitmapIndirect(b);
}

// En plein ecran 800x600 la fenetre du jeu etait toujours en (0,0) : le jeu place donc certaines
// fenetres et la souris par rapport au coin de l'ecran. On les ramene sur la fenetre du jeu.
static bool GameOffset(LONG x, LONG y, POINT *off) {
    if (!g_main || !IsWindow(g_main) || IsIconic(g_main)) return false;
    RECT c; GetClientRect(g_main, &c);
    MapWindowPoints(g_main, NULL, (POINT *)&c, 2);
    POINT p = { x, y };
    if (PtInRect(&c, p)) return false;                                    // deja sur la fenetre : position reelle
    if (x < 0 || y < 0 || x >= g_width || y >= g_height) return false;    // pas une coordonnee du jeu
    off->x = c.left; off->y = c.top;
    return off->x || off->y;
}

static HWND WINAPI My_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD st, int x, int y, int w, int h, HWND parent, HMENU m, HINSTANCE i, LPVOID l) {
    POINT o;
    if (!(st & WS_CHILD) && x != CW_USEDEFAULT && w > 0 && h > 0 && GameOffset(x, y, &o)) {
        Log("fenetre \"%s\" recalee de %d,%d (%dx%d)", name ? name : "", x, y, w, h);
        x += o.x; y += o.y;
    }
    return CreateWindowExA(ex, cls, name, st, x, y, w, h, parent, m, i, l);
}

static bool IsOtherTopLevel(HWND w) { return w != g_main && IsWindow(w) && !(GetWindowLongA(w, GWL_STYLE) & WS_CHILD); }

static BOOL WINAPI My_SetWindowPos(HWND w, HWND after, int x, int y, int cx, int cy, UINT f) {
    POINT o;
    if (!(f & SWP_NOMOVE) && IsOtherTopLevel(w) && GameOffset(x, y, &o)) { Log("SetWindowPos %p recale de %d,%d", w, x, y); x += o.x; y += o.y; }
    return SetWindowPos(w, after, x, y, cx, cy, f);
}

static BOOL WINAPI My_MoveWindow(HWND w, int x, int y, int cx, int cy, BOOL r) {
    POINT o;
    if (IsOtherTopLevel(w) && GameOffset(x, y, &o)) { Log("MoveWindow %p recale de %d,%d", w, x, y); x += o.x; y += o.y; }
    return MoveWindow(w, x, y, cx, cy, r);
}

// ---- souris retenue dans la fenetre. Ctrl+Tab la libere, un clic dans le jeu la reprend.
static CRITICAL_SECTION g_mouseCs;
static RECT g_gameClip; static bool g_hasGameClip, g_held, g_released;

static bool GameIsForeground() {
    DWORD pid = 0; HWND f = GetForegroundWindow();
    if (f) GetWindowThreadProcessId(f, &pid);
    return pid == GetCurrentProcessId();
}

static bool GameArea(RECT *c) {
    if (!g_main || !IsWindow(g_main) || IsIconic(g_main) || !IsWindowVisible(g_main)) return false;
    GetClientRect(g_main, c);
    MapWindowPoints(g_main, NULL, (POINT *)c, 2);
    return c->right > c->left && c->bottom > c->top;
}

static LONG Clamp(LONG v, LONG lo, LONG hi) { return v < lo ? lo : v > hi ? hi : v; }

// Une boite de dialogue qui deborde de la fenetre (impression...) doit rester accessible.
static bool OutsideDialog(const RECT &area) {
    HWND f = GetForegroundWindow(); RECT r, i;
    if (!f || f == g_main || !GetWindowRect(f, &r)) return false;
    return !IntersectRect(&i, &r, &area) || !EqualRect(&i, &r);
}

static void UpdateMouseHold() {
    EnterCriticalSection(&g_mouseCs);
    static bool comboWas; RECT area; POINT p;
    bool ok = GameIsForeground() && GameArea(&area) && !OutsideDialog(area);
    GUITHREADINFO gi; gi.cbSize = sizeof gi;
    if (ok && GetGUIThreadInfo(GetWindowThreadProcessId(g_main, NULL), &gi) && (gi.flags & (GUI_INMOVESIZE | GUI_SYSTEMMENUMODE))) ok = false;
    if (ok) {
        bool combo = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_TAB) & 0x8000);
        if (combo && !comboWas) { g_released = !g_released; Log("souris %s", g_released ? "liberee" : "reprise"); }
        comboWas = combo;
        GetCursorPos(&p);
        bool inside = PtInRect(&area, p), button = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (g_released && inside && button) g_released = false;
        if (g_released) ok = false;
        else if (!g_held && !inside) ok = false;                  // on attend qu'elle entre d'elle-meme
    } else g_released = false;
    if (ok) {
        RECT want = area, now;
        if (g_hasGameClip) {
            want.left = Clamp(g_gameClip.left, area.left, area.right);  want.right = Clamp(g_gameClip.right, area.left, area.right);
            want.top = Clamp(g_gameClip.top, area.top, area.bottom);    want.bottom = Clamp(g_gameClip.bottom, area.top, area.bottom);
        }
        if (!GetClipCursor(&now) || !EqualRect(&now, &want)) ClipCursor(&want);
        if (!g_held) Log("souris retenue");
        g_held = true;
    } else if (g_held) { ClipCursor(NULL); g_held = false; Log("souris rendue"); }
    LeaveCriticalSection(&g_mouseCs);
}

static DWORD WINAPI MouseThread(LPVOID) { for (;;) { UpdateMouseHold(); Sleep(30); } }

static void StartMouseHold() {
    if (!GetPrivateProfileIntA("affichage", "souris_retenue", 1, g_ini)) return;
    HANDLE h = CreateThread(NULL, 0, MouseThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static BOOL GameClip(const RECT *r) {
    EnterCriticalSection(&g_mouseCs);
    g_hasGameClip = r != NULL;
    if (r) g_gameClip = *r;
    bool held = g_held;
    LeaveCriticalSection(&g_mouseCs);
    if (held) UpdateMouseHold();
    return TRUE;
}

static BOOL WINAPI My_SetCursorPos(int x, int y) {
    POINT o;
    if (GameOffset(x, y, &o)) { x += o.x; y += o.y; }
    return SetCursorPos(x, y);
}

static BOOL WINAPI My_ClipCursor(const RECT *r) {
    POINT o; RECT c;
    if (r && GameOffset(r->left, r->top, &o)) { c = *r; OffsetRect(&c, o.x, o.y); r = &c; }
    return GameClip(r);
}

// GdgPtf (le jardin) dessine lui-meme le pointeur et fait defiler la vue aux bords, avec la position
// brute de la souris a l'ecran : on lui donne la position dans la fenetre. Hors de la fenetre, il
// garde la derniere position connue, ecartee des bords pour ne pas defiler tout seul.
static BOOL WINAPI Ptf_GetCursorPos(POINT *p) {
    static POINT last = { 400, 250 };
    RECT a; POINT q;
    if (g_debug) g_perf.tick = Ms();
    if (!GetCursorPos(&q)) return FALSE;
    if (!GameArea(&a)) { *p = last; return TRUE; }
    if (GameIsForeground() && PtInRect(&a, q)) {
        p->x = q.x - a.left; p->y = q.y - a.top;
        last.x = Clamp(p->x, 2, a.right - a.left - 3); last.y = Clamp(p->y, 2, a.bottom - a.top - 3);
    } else *p = last;
    return TRUE;
}

// Seule sa boite de dialogue (code a partir de +0xB000) utilise deja de vraies coordonnees d'ecran.
static bool PtfRealCoords(void *ret) { return (DWORD)((BYTE *)ret - (BYTE *)GetModuleHandleA("GdgPtf.dll")) >= 0xB000; }

static BOOL WINAPI Ptf_SetCursorPos(int x, int y) {
    RECT a;
    if (PtfRealCoords(__builtin_return_address(0)) || !GameArea(&a)) return My_SetCursorPos(x, y);
    return GameIsForeground() ? SetCursorPos(x + a.left, y + a.top) : TRUE;
}

static BOOL WINAPI Ptf_ClipCursor(const RECT *r) {
    RECT a, c;
    if (!r || PtfRealCoords(__builtin_return_address(0)) || !GameArea(&a)) return My_ClipCursor(r);
    c = *r; OffsetRect(&c, a.left, a.top);
    return GameClip(&c);
}

// ---- animations sonores (Smacker)
// Smacker n'avance d'une image que lorsque le son l'a rattrapee. Si le son cale, l'animation attend pour
// toujours. Apres une demi-seconde sur la meme image, on la fait donc avancer a sa cadence normale.
struct SmackWatch { BYTE *smk; DWORD frame, since, seen; bool stuck; };
static int (WINAPI *g_smackWait)(BYTE *);

static int WINAPI Lib_SmackWait(BYTE *smk) {
    static SmackWatch watch[16];
    int wait = g_smackWait(smk);
    if (!smk) return wait;
    DWORD now = timeGetTime(), frame = *(DWORD *)(smk + 0x374);
#ifdef TEST_BLOCAGE
    if (*(DWORD *)(smk + 0x0C) == 54 && frame >= 7) wait = 1;    // simule un son cale pendant la phrase du heros
#endif
    SmackWatch *w = NULL, *oldest = watch;
    for (SmackWatch *i = watch; i < watch + 16; i++) {
        if (i->smk == smk) { w = i; break; }
        if (now - i->seen > now - oldest->seen) oldest = i;
    }
    if (!w || now - w->seen > 300) { if (!w) w = oldest; w->smk = smk; w->frame = frame; w->since = now; w->stuck = false; }
    if (w->frame != frame) { w->frame = frame; w->since = now; }
    w->seen = now;
    if (!wait) { w->stuck = false; return 0; }
    int step = *(int *)(smk + 0x10);                               // > 0 : ms, < 0 : centiemes de ms
    DWORD ms = step > 0 ? step : step < 0 ? -step / 100 : 100;
    if (now - w->since < (w->stuck ? ms : ms + 500)) return wait;
    if (!w->stuck) Log("son cale : animation relancee a l'image %lu/%lu", frame, *(DWORD *)(smk + 0x0C));
    w->stuck = true;
    return 0;
}

// ---- ecran de choix du joueur (GdgWel)
// Le heros dit une phrase, puis le jeu le remplace par un bouton a son image. Si la phrase traine, la relance
// prevue apres 30 s d'inactivite cache le heros avant la fin et le bouton n'apparait jamais. On ignore donc la
// relance tant que la phrase n'est pas finie.
static TIMERPROC g_welTimeout;

static void CALLBACK Wel_Timeout(HWND h, UINT msg, UINT_PTR id, DWORD t) {
    BYTE *wel = (BYTE *)GetModuleHandleA("GdgWel.dll");
    BYTE *screen = wel ? *(BYTE **)(wel + 0xB1DC) : NULL;
    BYTE *speech = screen ? *(BYTE **)(screen + 0x64) : NULL;
    if (speech && *(void **)(speech + 0x1A0)) { Log("relance ignoree : le heros parle encore"); return; }   // rappel de fin en attente
    g_welTimeout(h, msg, id, t);
}

static UINT_PTR WINAPI Wel_SetTimer(HWND h, UINT_PTR id, UINT ms, TIMERPROC proc) {
    BYTE *wel = (BYTE *)GetModuleHandleA("GdgWel.dll");
    if (wel && (BYTE *)proc == wel + 0x2560) { g_welTimeout = proc; proc = Wel_Timeout; }
    return SetTimer(h, id, ms, proc);
}

static void InstallHooks() {
    static bool done; if (done) return;
    done = true;
    static const char *mods[] = { "Gdg.exe", "GdgLib.dll", "GdgWel.dll", "GdgPtf.dll", "GdgRsc.dll", "GdgInt.dll", "GdgExo.dll", "GdgLec.dll", "GdgTor.dll", "GdgDec.dll", "GdgAid.dll", "GdgNet.dll", "mfc42.dll" };
    static const struct { const char *dll, *name; void *repl; } hooks[] = {
        { "GDI32.dll",  "CreateBitmapIndirect", (void *)My_CreateBitmapIndirect },
        { "USER32.dll", "PeekMessageA",         (void *)My_PeekMessageA },
        { "USER32.dll", "CreateWindowExA",      (void *)My_CreateWindowExA },
        { "USER32.dll", "SetWindowPos",         (void *)My_SetWindowPos },
        { "USER32.dll", "MoveWindow",           (void *)My_MoveWindow },
        { "USER32.dll", "SetCursorPos",         (void *)My_SetCursorPos },
        { "USER32.dll", "ClipCursor",           (void *)My_ClipCursor },
    };
    for (unsigned i = 0; i < sizeof mods / sizeof *mods; i++) {
        HMODULE m = GetModuleHandleA(mods[i]);
        if (!m) { Log("module %s absent", mods[i]); continue; }
        for (unsigned k = 0; k < sizeof hooks / sizeof *hooks; k++)
            if (PatchImport(m, hooks[k].dll, hooks[k].name, hooks[k].repl, NULL)) Log("%s : %s intercepte", mods[i], hooks[k].name);
    }
    HMODULE ptf = GetModuleHandleA("GdgPtf.dll");
    if (PatchImport(ptf, "USER32.dll", "GetCursorPos", (void *)Ptf_GetCursorPos, NULL)
        && PatchImport(ptf, "USER32.dll", "SetCursorPos", (void *)Ptf_SetCursorPos, NULL)
        && PatchImport(ptf, "USER32.dll", "ClipCursor", (void *)Ptf_ClipCursor, NULL)) Log("souris du jardin corrigee");
    if (PatchImport(GetModuleHandleA("GdgLib.dll"), "smackw32.dll", "_SmackWait@4", (void *)Lib_SmackWait, (void **)&g_smackWait)) Log("animations sonores surveillees");
    if (PatchImport(GetModuleHandleA("GdgWel.dll"), "USER32.dll", "SetTimer", (void *)Wel_SetTimer, NULL)) Log("ecran du joueur corrige");
    StartMouseHold();
}

extern "C" HRESULT WINAPI Gdg_DirectDrawCreate(GUID *, LPDIRECTDRAW *o, IUnknown *) {
    if (!o) return DDERR_INVALIDPARAMS;
    Log("DirectDrawCreate");
    InstallHooks();
    *o = new Draw;
    return DD_OK;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_cs);
        InitializeCriticalSection(&g_mouseCs);
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        char *p = strrchr(g_dir, '\\');
        if (p) p[1] = 0;
        snprintf(g_ini, sizeof g_ini, "%scorrectif.ini", g_dir);
        g_debug = GetPrivateProfileIntA("affichage", "journal", 0, g_ini) != 0;
        g_idleSleep = GetPrivateProfileIntA("affichage", "pause", 1, g_ini);
        int oneCpu = GetPrivateProfileIntA("affichage", "un_coeur", 1, g_ini);
        if (oneCpu) SetProcessAffinityMask(GetCurrentProcess(), 1);
        timeBeginPeriod(1);                                        // sinon Sleep(1) dure 15 ms
        Log("---- demarrage (pause=%d un_coeur=%d)", g_idleSleep, oneCpu);
        LoadGameFonts();
    }
    return TRUE;
}
