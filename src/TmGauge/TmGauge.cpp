// TmGauge.cpp —— TrafficMonitor 任务栏自绘插件：上下双环 + 网速两行
// 纯 Win32，不依赖 MFC（本机 BuildTools 未装 atlmfc）
#include "../include/PluginInterface.h"
#include <windows.h>
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#include <gdiplus.h>
#include <string>
#include <mutex>
#include <algorithm>
#pragma comment(lib, "gdiplus.lib")

using namespace Gdiplus;

static const wchar_t* ITEM_ID = L"TmGauge";

// ---------------- 配置 ----------------
struct Settings
{
    double stroke = 2.6;   // 环描边（96dpi 像素）
    int    ring = 20;      // 环直径
    int    gap = 1;        // 环与网速之间间距
    int    block = 30;     // 网速数值区宽度（最宽样本 0.1M=26px + GDI+ 内缩余量）
    int    pad = 0;
    double temp_pt = 9.0;  // 温度字号（与网速同尺寸）
    double sp_pt = 9.0;    // 网速字号
};

static Settings g_set;
static std::wstring g_ini_path;
static ITrafficMonitor* g_app = nullptr;
static std::mutex g_mutex;
static ITMPlugin::MonitorInfo g_info{};
static bool g_demo = false;
static bool g_dbg = false;
static int g_demo_temp = -1;

static void LogLine(const wchar_t* msg)
{
    wchar_t path[MAX_PATH] = { 0 };
    if (GetTempPathW(MAX_PATH, path) == 0) return;
    std::wstring log = std::wstring(path) + L"tmgauge.log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, log.c_str(), L"a, ccs=UTF-8") == 0 && f)
    {
        fwprintf(f, L"%lu draw %ls\n", GetTickCount(), msg);
        fclose(f);
    }
}

static void LoadSettings()
{
    if (g_ini_path.empty()) return;
    double s = GetPrivateProfileIntW(L"gauge", L"stroke_x10", 26, g_ini_path.c_str()) / 10.0;
    if (s < 1.0 || s > 6.0) s = 2.6;
    g_set.stroke = s;
    g_set.temp_pt = GetPrivateProfileIntW(L"gauge", L"temp_pt_x10", 70, g_ini_path.c_str()) / 10.0;
    g_set.sp_pt = GetPrivateProfileIntW(L"gauge", L"speed_pt_x10", 90, g_ini_path.c_str()) / 10.0;
}

static void SaveSettings()
{
    if (g_ini_path.empty()) return;
    wchar_t buf[32];
    swprintf_s(buf, L"%d", (int)(g_set.stroke * 10 + 0.5));
    WritePrivateProfileStringW(L"gauge", L"stroke_x10", buf, g_ini_path.c_str());
    swprintf_s(buf, L"%d", (int)(g_set.temp_pt * 10 + 0.5));
    WritePrivateProfileStringW(L"gauge", L"temp_pt_x10", buf, g_ini_path.c_str());
    swprintf_s(buf, L"%d", (int)(g_set.sp_pt * 10 + 0.5));
    WritePrivateProfileStringW(L"gauge", L"speed_pt_x10", buf, g_ini_path.c_str());
}

// ---------------- 格式化网速 ----------------
static void FormatSpeed(unsigned long long bytes_per_sec, wchar_t* out, int cch)
{
    // 规则：数字最多两位（0.1K / 10K / 9.9M / 0.2G），满 100 就进位到下一个单位。
    // 因此 135K -> 0.1M，不会出现三位数导致换行。
    static const wchar_t* units[] = { L"B", L"K", L"M", L"G", L"T" };
    double m = (double)bytes_per_sec;
    int u = 0;
    while (m >= 100.0 && u < 4)
    {
        m /= 1024.0;
        ++u;
    }
    if (m >= 10.0) swprintf_s(out, cch, L"%.0f%ls", m, units[u]);
    else           swprintf_s(out, cch, L"%.1f%ls", m, units[u]);
}

// ---------------- GDI 文本（绕开 GDI+ DrawString 的 phantom 内缩） ----------------
static HFONT MakeFont(int px, bool bold)
{
    LOGFONTW lf{};
    lf.lfHeight = -px;
    // 数字用 Segoe UI Semibold：比雅黑常规更结实，小字号下笔画不糊
    lf.lfWeight = FW_SEMIBOLD;   // 左右同字重，保持一致
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    HFONT f = CreateFontIndirectW(&lf);
    if (f == nullptr)
    {
        wcscpy_s(lf.lfFaceName, L"Microsoft YaHei");
        f = CreateFontIndirectW(&lf);
    }
    return f;
}

// 右对齐绘制：返回实际文字宽度
static int GdiTextRight(HDC dc, const wchar_t* t, int px, bool bold, int right, int cy, COLORREF col)
{
    HFONT f = MakeFont(px, bold);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    SetTextColor(dc, col);
    SetBkMode(dc, TRANSPARENT);
    int x = right - sz.cx;
    int y = cy - sz.cy / 2;
    ExtTextOutW(dc, x, y, 0, nullptr, t, (UINT)wcslen(t), nullptr);
    SelectObject(dc, old);
    DeleteObject(f);
    return sz.cx;
}

// 居中绘制：字号过大时自动降档，返回最终字号
static int GdiTextCenterFit(HDC dc, const wchar_t* t, int px_max, int px_min, bool bold,
    int cx, int cy, int max_w, COLORREF col, COLORREF halo)
{
    int px = px_max;
    HFONT f = MakeFont(px, bold);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz{};
    for (; px > px_min; --px)
    {
        GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
        if (sz.cx <= max_w) break;
        SelectObject(dc, old);
        DeleteObject(f);
        f = MakeFont(px, bold);
        old = SelectObject(dc, f);
    }
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    int x = cx - sz.cx / 2;
    int y = cy - sz.cy / 2;
    // 先画描边光晕（8 向偏移），再画正文
    SetBkMode(dc, TRANSPARENT);
    if (halo != col)
    {
        SetTextColor(dc, halo);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                if (dx || dy) ExtTextOutW(dc, x + dx, y + dy, 0, nullptr, t, (UINT)wcslen(t), nullptr);
    }
    SetTextColor(dc, col);
    ExtTextOutW(dc, x, y, 0, nullptr, t, (UINT)wcslen(t), nullptr);
    SelectObject(dc, old);
    DeleteObject(f);
    return px;
}

// ---------------- 绘制 ----------------
static int CalcWidth()
{
    return 58;   // 1(左距)+22(温度胶囊)+2(间距)+32(网速胶囊)+1(右距)
}

static void DrawRing(Graphics& g, float cx, float cy, float d, float stroke, float pct, Color track, Color fill)
{
    float r = d / 2 - stroke / 2;
    RectF box(cx - r, cy - r, r * 2, r * 2);
    Pen pen_track(track, stroke);
    g.DrawEllipse(&pen_track, box);
    if (pct > 0.001f)
    {
        Pen pen_fill(fill, stroke);
        pen_fill.SetStartCap(LineCapRound);
        pen_fill.SetEndCap(LineCapRound);
        g.DrawArc(&pen_fill, box, -90.0f, 360.0f * min(1.0f, pct));
    }
}

// ---------------- 选项对话框（无资源、纯 Win32 模态窗口） ----------------
namespace
{
    const wchar_t* OPT_CLASS = L"TmGaugeOptWnd";

    struct OptCtx
    {
        HWND track = nullptr;
        HWND value = nullptr;
        HWND preview = nullptr;
        bool ok = false;
    };

    void DrawPreview(HWND hPreview, double stroke)
    {
        RECT rc;
        GetClientRect(hPreview, &rc);
        HDC hdc = GetDC(hPreview);
        Graphics g(hdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        SolidBrush bg(Color(255, 245, 246, 249));
        g.FillRectangle(&bg, RectF(0, 0, (REAL)rc.right, (REAL)rc.bottom));

        float ring = 24.0f;
        float cx = 14 + ring / 2;
        Color track(255, 198, 203, 217), cpu(255, 41, 121, 214), gpu(255, 139, 92, 246);
        FontFamily fam(L"Microsoft YaHei");
        Font f(&fam, 9.0f, FontStyleBold, UnitPixel);
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        sf.SetFormatFlags(StringFormatFlagsNoWrap);
        SolidBrush br(Color(255, 30, 32, 42));

        float cy[2] = { 12.0f, 36.0f };
        float pct[2] = { 0.35f, 0.62f };
        Color col[2] = { cpu, gpu };
        const wchar_t* sTemp[2] = { L"45°", L"38°" };
        for (int i = 0; i < 2; ++i)
        {
            DrawRing(g, cx, cy[i], ring, (float)stroke, pct[i], track, col[i]);
            g.DrawString(sTemp[i], -1, &f, RectF(cx - ring / 2, cy[i] - ring / 2, ring, ring), &sf, &br);
        }
        ReleaseDC(hPreview, hdc);
    }

    LRESULT CALLBACK OptProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        OptCtx* ctx = (OptCtx*)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
        switch (msg)
        {
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK && ctx)
            {
                ctx->ok = true;
                DestroyWindow(hWnd);
                return 0;
            }
            if (LOWORD(wParam) == IDCANCEL)
            {
                DestroyWindow(hWnd);
                return 0;
            }
            break;
        case WM_HSCROLL:
            if (ctx && (HWND)lParam == ctx->track)
            {
                int pos = (int)SendMessageW(ctx->track, TBM_GETPOS, 0, 0);
                wchar_t buf[32];
                swprintf_s(buf, L"%.1f px", pos / 10.0);
                SetWindowTextW(ctx->value, buf);
                DrawPreview(ctx->preview, pos / 10.0);
            }
            return 0;
        case WM_PAINT:
            {
                PAINTSTRUCT ps;
                HDC hdc = BeginPaint(hWnd, &ps);
                RECT rc;
                GetClientRect(hWnd, &rc);
                FillRect(hdc, &rc, (HBRUSH)(COLOR_BTNFACE + 1));
                EndPaint(hWnd, &ps);
            }
            if (ctx && ctx->preview) DrawPreview(ctx->preview, (double)g_set.stroke);
            return 0;
        case WM_CLOSE:
            DestroyWindow(hWnd);
            return 0;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    // 返回 true 表示用户点了「确定」
    bool ShowOptionsWnd(HWND parent)
    {
        static HINSTANCE hInst = []() { HINSTANCE h = nullptr; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&ShowOptionsWnd, &h); return h; }();
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = OptProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = OPT_CLASS;
        RegisterClassExW(&wc);

        const int W = 344, H = 236;
        int px = 0, py = 0;
        if (parent)
        {
            RECT pr;
            GetWindowRect(parent, &pr);
            px = pr.left + ((pr.right - pr.left) - W) / 2;
            py = pr.top + ((pr.bottom - pr.top) - H) / 2;
        }

        HWND hWnd = CreateWindowExW(WS_EX_DLGMODALFRAME, OPT_CLASS, L"双环监控 - 设置",
            WS_POPUP | WS_CAPTION | WS_SYSMENU, px, py, W, H, parent, nullptr, hInst, nullptr);
        if (!hWnd) return false;

        OptCtx ctx;
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)&ctx);

        CreateWindowExW(0, L"STATIC", L"环描边粗细：", WS_CHILD | WS_VISIBLE,
            16, 14, 120, 20, hWnd, nullptr, hInst, nullptr);
        ctx.track = CreateWindowExW(0, L"msctls_trackbar32", L"",
            WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS, 16, 36, 250, 32, hWnd, (HMENU)1001, hInst, nullptr);
        SendMessageW(ctx.track, TBM_SETRANGE, TRUE, MAKELPARAM(15, 60));
        SendMessageW(ctx.track, TBM_SETTICFREQ, 5, 0);
        SendMessageW(ctx.track, TBM_SETPOS, TRUE, (LPARAM)(int)(g_set.stroke * 10 + 0.5));
        ctx.value = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            274, 44, 50, 20, hWnd, nullptr, hInst, nullptr);
        {
            wchar_t buf[32];
            swprintf_s(buf, L"%.1f px", g_set.stroke);
            SetWindowTextW(ctx.value, buf);
        }
        ctx.preview = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
            16, 78, 100, 52, hWnd, (HMENU)1002, hInst, nullptr);
        CreateWindowExW(0, L"STATIC", L"左：CPU 占用 + CPU 温度",
            WS_CHILD | WS_VISIBLE, 124, 86, 200, 18, hWnd, nullptr, hInst, nullptr);
        CreateWindowExW(0, L"STATIC", L"右：内存占用 + GPU 温度",
            WS_CHILD | WS_VISIBLE, 124, 106, 200, 18, hWnd, nullptr, hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            196, 176, 62, 26, hWnd, (HMENU)IDOK, hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            266, 176, 62, 26, hWnd, (HMENU)IDCANCEL, hInst, nullptr);

        if (parent) EnableWindow(parent, FALSE);
        ShowWindow(hWnd, SW_SHOW);
        UpdateWindow(hWnd);

        MSG msg;
        while (IsWindow(hWnd) && GetMessageW(&msg, nullptr, 0, 0))
        {
            if (!IsDialogMessageW(hWnd, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (parent) EnableWindow(parent, TRUE);

        bool changed = false;
        if (ctx.ok)
        {
            int pos = (int)SendMessageW(ctx.track, TBM_GETPOS, 0, 0);
            double s = pos / 10.0;
            if (s >= 1.5 && s <= 6.0)
            {
                g_set.stroke = s;
                SaveSettings();
                changed = true;
            }
        }
        return changed;
    }
}

class CGaugeItem : public IPluginItem
{
public:
    const wchar_t* GetItemName() const override { return L"双环监控"; }
    const wchar_t* GetItemId() const override { return ITEM_ID; }
    const wchar_t* GetItemLableText() const override { return L""; }
    const wchar_t* GetItemValueText() const override { return L""; }
    const wchar_t* GetItemValueSampleText() const override { return L""; }
    bool IsCustomDraw() const override { return true; }
    int  GetItemWidth() const override { return CalcWidth(); }
    int  IsDoubleLineExclusive() const override { return 1; }

    void DrawItem(void* hDC, int x, int y, int w, int h, bool dark_mode) override
    {
        ITMPlugin::MonitorInfo info;
        { std::lock_guard<std::mutex> lk(g_mutex); info = g_info; }

        HDC hdc = (HDC)hDC;
        Graphics g(hdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

        // 缩放基准：设计稿按 96DPI、48px 高绘制。实际高度已含 DPI 放大，
        // 因此 scale = 实际高度 / (48 * dpi/96)，这样 150% DPI 下仍是 1.0。
        int dpi = 96;
        if (g_app != nullptr)
        {
            int d = g_app->GetDPI(ITrafficMonitor::DPI_TASKBAR);
            if (d > 48 && d < 480) dpi = d;
        }
        const float design_h = 48.0f * dpi / 96.0f;
        const float scale = (design_h > 0) ? (h / design_h) : 1.0f;
        const float pad = g_set.pad * scale;
        const float ring = g_set.ring * scale;
        const float gap = g_set.gap * scale;
        const float block = g_set.block * scale;
        const float stroke = (float)g_set.stroke * scale;

        Color cpu_col(255, 41, 121, 214);
        Color mem_col(255, 139, 92, 246);
        Color txt = dark_mode ? Color(255, 238, 238, 242) : Color(255, 28, 30, 40);
        Color halo = dark_mode ? Color(255, 24, 26, 32) : Color(255, 255, 255, 255);
        Color tube = dark_mode ? Color(255, 52, 55, 66) : Color(255, 232, 236, 245);
        Color warm(255, 214, 59, 59);

        FontFamily fam(L"Microsoft YaHei");

        StringFormat sf_center;
        sf_center.SetAlignment(StringAlignmentCenter);
        sf_center.SetLineAlignment(StringAlignmentCenter);
        sf_center.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);

        const float pad_x = 1 * scale;
        const float pill_h = 18 * scale;
        const float left_w = 22 * scale;
        const float gap_x = 2 * scale;
        const float right_w = w - pad_x * 2 - left_w - gap_x;
        const float left_x = x + pad_x;
        const float right_x = left_x + left_w + gap_x;
        const float cy[2] = { y + h * 0.25f, y + h * 0.75f };

        // 数值自动缩放：宽度不够就降字号（8pt -> 6pt，每次 0.5）
        auto measure = [&](const wchar_t* t, REAL pt, int style) -> float {
            Font f(&fam, pt, style, UnitPixel);
            RectF layout(0, 0, 400 * scale, 100 * scale), bound;
            g.MeasureString(t, -1, &f, layout, &sf_center, &bound);
            return bound.Width - 6 * scale;
        };
        auto fit_pt = [&](const wchar_t* t, REAL base_pt, int style, float avail) -> REAL {
            REAL pt = base_pt;
            while (pt > 6.0f && measure(t, pt, style) > avail) pt -= 0.5f;
            return pt;
        };
        auto draw_outlined = [&](const wchar_t* t, REAL pt, int style, const RectF& rect) {
            GraphicsPath path;
            path.AddString(t, -1, &fam, style, pt, rect, &sf_center);
            // 先粗描边打底（光晕），再填充文字，避免描边吃掉笔画
            Pen pen(halo, 2.2f * scale);
            pen.SetLineJoin(LineJoinRound);
            g.DrawPath(&pen, &path);
            SolidBrush br(txt);
            g.FillPath(&br, &path);
        };

        wchar_t tbuf[2][16];
        int temps[2] = { info.cpu_temperature, info.gpu_temperature };
        int usages[2] = { info.cpu_usage, info.memory_usage };
        Color cols[2] = { cpu_col, mem_col };

        for (int k = 0; k < 2; ++k)
        {
            RectF tubeRect(left_x, cy[k] - pill_h / 2, left_w, pill_h);
            float r = 4 * scale;
            GraphicsPath tubePath;
            tubePath.AddArc(tubeRect.X, tubeRect.Y, r * 2, r * 2, 180, 90);
            tubePath.AddArc(tubeRect.GetRight() - r * 2, tubeRect.Y, r * 2, r * 2, 270, 90);
            tubePath.AddArc(tubeRect.GetRight() - r * 2, tubeRect.GetBottom() - r * 2, r * 2, r * 2, 0, 90);
            tubePath.AddArc(tubeRect.X, tubeRect.GetBottom() - r * 2, r * 2, r * 2, 90, 90);
            tubePath.CloseFigure();
            SolidBrush br_tube(tube);
            g.FillPath(&br_tube, &tubePath);

            // 占用液面：越高越深（alpha 70 -> 235），底部上升
            float ratio = usages[k] <= 0 ? 0.0f : (usages[k] >= 100 ? 1.0f : usages[k] / 100.0f);
            int alpha = (int)(70 + 165 * ratio);
            GraphicsState st = g.Save();
            g.SetClip(&tubePath);
            float inner_bottom = tubeRect.GetBottom() - 1 * scale;
            float inner_top = tubeRect.Y + 1 * scale;
            float level = inner_bottom - (inner_bottom - inner_top) * ratio;
            if (inner_bottom - level < 2 * scale) level = inner_bottom - 2 * scale;
            SolidBrush br_liq(Color((BYTE)alpha, cols[k].GetR(), cols[k].GetG(), cols[k].GetB()));
            g.FillRectangle(&br_liq, RectF(tubeRect.X, level, tubeRect.Width, inner_bottom - level));
            Pen pen_hi(Color(120, 255, 255, 255), 1 * scale);
            g.DrawLine(&pen_hi, PointF(tubeRect.X + 2 * scale, level), PointF(tubeRect.GetRight() - 2 * scale, level));
            g.Restore(st);

            Pen pen_edge(usages[k] >= 95 ? Color(255, 200, 40, 40) : Color(60, 40, 60, 90), 1 * scale);
            g.DrawPath(&pen_edge, &tubePath);

            if (g_demo_temp >= 0) swprintf_s(tbuf[k], L"%d°", g_demo_temp);
            else if (temps[k] > 0) swprintf_s(tbuf[k], L"%d°", temps[k]);
            else              wcscpy_s(tbuf[k], L"--");
            {
                HDC dc = g.GetHDC();
                int px_max = (int)(g_set.temp_pt * scale * 96.0 / 72.0);
                COLORREF c = (temps[k] >= 85) ? RGB(214, 59, 59) : RGB(txt.GetR(), txt.GetG(), txt.GetB());
                COLORREF h = RGB(halo.GetR(), halo.GetG(), halo.GetB());
                GdiTextCenterFit(dc, tbuf[k], px_max, (int)(8 * scale), true,
                    (int)(tubeRect.X + tubeRect.Width / 2), (int)(tubeRect.Y + tubeRect.Height / 2),
                    (int)(left_w - 2 * scale), c, h);
                g.ReleaseHDC(dc);
            }
        }

        // 网速：右列胶囊 + 左三角方向 + 数值右对齐
        wchar_t spd[2][32];
        if (g_demo)
        {
            wcscpy_s(spd[0], L"0.1M");
            wcscpy_s(spd[1], L"9.9M");
        }
        else
        {
            FormatSpeed(info.up_speed, spd[0], 32);
            FormatSpeed(info.down_speed, spd[1], 32);
        }

        StringFormat sf_right;
        sf_right.SetAlignment(StringAlignmentFar);
        sf_right.SetLineAlignment(StringAlignmentCenter);
        sf_right.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);

        for (int k = 0; k < 2; ++k)
        {
            RectF bg(right_x, cy[k] - pill_h / 2, right_w, pill_h);
            float r = 4 * scale;
            GraphicsPath path;
            path.AddArc(bg.X, bg.Y, r * 2, r * 2, 180, 90);
            path.AddArc(bg.GetRight() - r * 2, bg.Y, r * 2, r * 2, 270, 90);
            path.AddArc(bg.GetRight() - r * 2, bg.GetBottom() - r * 2, r * 2, r * 2, 0, 90);
            path.AddArc(bg.X, bg.GetBottom() - r * 2, r * 2, r * 2, 90, 90);
            path.CloseFigure();
            // 底色跟随左侧液面：同色系，浓度取左侧液面 alpha 的 1/4（18 -> 58）
            int liq_alpha = (int)(70 + 165 * (usages[k] <= 0 ? 0.0f : (usages[k] >= 100 ? 1.0f : usages[k] / 100.0f)));
            int tint_alpha = 18 + (liq_alpha - 70) / 4;
            SolidBrush br_bg(Color((BYTE)tint_alpha, cols[k].GetR(), cols[k].GetG(), cols[k].GetB()));
            g.FillPath(&br_bg, &path);

            // 方向用背景大三角表达：上传为▲（底边在下、尖在上），下载为▼（底边在上、尖在下）
            {
                GraphicsState stp = g.Save();
                g.SetClip(&path);
                int pat_alpha = 70 + (int)(110 * (usages[k] <= 0 ? 0.0f : (usages[k] >= 100 ? 1.0f : usages[k] / 100.0f)));
                SolidBrush br_tri(Color((BYTE)pat_alpha, cols[k].GetR(), cols[k].GetG(), cols[k].GetB()));
                PointF tp[3];
                const float inset = 1 * scale;
                if (k == 0)
                {
                    tp[0] = PointF(bg.X + inset, bg.GetBottom() - inset);
                    tp[1] = PointF(bg.GetRight() - inset, bg.GetBottom() - inset);
                    tp[2] = PointF(bg.X + bg.Width / 2, bg.Y + inset);
                }
                else
                {
                    tp[0] = PointF(bg.X + inset, bg.Y + inset);
                    tp[1] = PointF(bg.GetRight() - inset, bg.Y + inset);
                    tp[2] = PointF(bg.X + bg.Width / 2, bg.GetBottom() - inset);
                }
                g.FillPolygon(&br_tri, tp, 3);
                g.Restore(stp);
            }

            {
                HDC dc = g.GetHDC();
                int px = (int)(g_set.sp_pt * scale * 96.0 / 72.0);
                COLORREF c = RGB(txt.GetR(), txt.GetG(), txt.GetB());
                int drawn = GdiTextRight(dc, spd[k], px, false, (int)(bg.GetRight() - 1 * scale),
                    (int)(bg.Y + bg.Height / 2), c);
                if (g_dbg)
                {
                    static DWORD last_dbg[2] = { 0, 0 };
                    if (GetTickCount() - last_dbg[k] > 2000)
                    {
                        last_dbg[k] = GetTickCount();
                        wchar_t lb[300];
                        swprintf_s(lb, L"k=%d txt=%ls px=%d drawn=%d right=%d pillw=%.1f",
                            k, spd[k], px, drawn, (int)(bg.GetRight() - 1 * scale), bg.Width);
                        LogLine(lb);
                    }
                }
                g.ReleaseHDC(dc);
            }
        }
    }

    // 不拦截鼠标事件：右键交回宿主，保留原有的「设置/选项/退出」菜单
    int OnMouseEvent(MouseEventType, int, int, void*, int) override { return 0; }
};

static CGaugeItem g_item;

class CTmPlugin : public ITMPlugin
{
public:
    IPluginItem* GetItem(int index) override { return index == 0 ? &g_item : nullptr; }

    void DataRequired() override
    {
        // 数据由 OnMonitorInfo 推送，这里无需额外获取
    }

    void OnMonitorInfo(const MonitorInfo& mi) override
    {
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_info = mi;
        }   // 先释放锁，避免日志 I/O 阻塞 UI 线程绘制
        // 调试日志：每秒最多一条，便于核对 up/down 是否不同
        static DWORD last = 0;
        DWORD now = GetTickCount();
        if (now - last > 1000)
        {
            last = now;
            wchar_t path[MAX_PATH] = { 0 };
            if (GetTempPathW(MAX_PATH, path) > 0)
            {
                std::wstring log = std::wstring(path) + L"tmgauge.log";
                FILE* f = nullptr;
                if (_wfopen_s(&f, log.c_str(), L"a, ccs=UTF-8") == 0 && f)
                {
                    fwprintf(f, L"%lu up=%llu down=%llu cpu=%d mem=%d cput=%d gput=%d\n",
                        now, mi.up_speed, mi.down_speed, mi.cpu_usage, mi.memory_usage, mi.cpu_temperature, mi.gpu_temperature);
                    fclose(f);
                }
            }
        }
    }

    const wchar_t* GetInfo(PluginInfoIndex index) override
    {
        switch (index)
        {
        case TMI_NAME:        return L"双环监控";
        case TMI_DESCRIPTION: return L"任务栏自绘：CPU 占用环 + CPU 温度、内存占用环 + 显卡温度、上传/下载速度";
        case TMI_AUTHOR:      return L"local";
        case TMI_COPYRIGHT:   return L"";
        case TMI_VERSION:     return L"1.0";
        case TMI_URL:         return L"";
        default:              return L"";
        }
    }

    void OnExtenedInfo(ExtendedInfoIndex index, const wchar_t* data) override
    {
        if (index == EI_CONFIG_DIR && data)
        {
            g_ini_path = std::wstring(data) + L"\\TmGauge.ini";
            LoadSettings();
        }
    }

    void OnInitialize(ITrafficMonitor* pApp) override { g_app = pApp; }

    OptionReturn ShowOptionsDialog(void* hParent) override
    {
        return ShowOptionsWnd((HWND)hParent) ? OR_OPTION_CHANGED : OR_OPTION_UNCHANGED;
    }
};

static CTmPlugin g_plugin;

// GDI+ 生命周期：不在 DllMain 里启动（loader lock 风险），首次取实例时启动
static ULONG_PTR g_gdiplus_token = 0;

static void EnsureGdiplus()
{
    static std::once_flag once;
    std::call_once(once, []() {
        GdiplusStartupInput gsi;
        if (GdiplusStartup(&g_gdiplus_token, &gsi, nullptr) != Ok)
            g_gdiplus_token = 0;
    });
}

extern "C" __declspec(dllexport) void TmGaugeFormatTest(unsigned long long v, wchar_t* out, int cch)
{
    FormatSpeed(v, out, cch);
}

extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance()
{
    EnsureGdiplus();
    {
        wchar_t buf[8] = { 0 };
        g_demo = GetEnvironmentVariableW(L"TM_GAUGE_DEMO", buf, 8) > 0;
        g_dbg = GetEnvironmentVariableW(L"TM_GAUGE_DEBUG", buf, 8) > 0;
        wchar_t tbuf2[16] = { 0 };
        if (GetEnvironmentVariableW(L"TM_GAUGE_DEMO_TEMP", tbuf2, 16) > 0) g_demo_temp = _wtoi(tbuf2);
    }
    return &g_plugin;
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_DETACH && g_gdiplus_token != 0)
    {
        GdiplusShutdown(g_gdiplus_token);
        g_gdiplus_token = 0;
    }
    return TRUE;
}




