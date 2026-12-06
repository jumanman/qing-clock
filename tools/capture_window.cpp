// 悬浮窗截图工具（开发期用于生成 README 截图，不参与产品构建）
// 自身声明 PER_MONITOR_AWARE_V2，与产品程序坐标系统一致，
// 避免非 DPI 感知进程的坐标虚拟化导致截错区域。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdio>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace {

struct Probe {
    HWND hwnd = nullptr;
};

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM param)
{
    wchar_t cls[256] = {};
    GetClassNameW(hwnd, cls, 256);
    if (wcsstr(cls, L"FloatingLightClock") != nullptr) {
        auto* p = reinterpret_cast<Probe*>(param);
        if (p->hwnd == nullptr) {
            p->hwnd = hwnd;
        }
    }
    return TRUE;
}

// 把 BGRA 的 DIB 像素写成 24 位 BMP 文件
bool SaveBmp(const wchar_t* path, const void* bits, int w, int h, int stride)
{
    const int rowSize = ((w * 3 + 3) / 4) * 4;
    const DWORD dataSize = static_cast<DWORD>(rowSize) * static_cast<DWORD>(h);

    BITMAPFILEHEADER fh {};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + dataSize;

    BITMAPINFOHEADER ih {};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = h;
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = dataSize;

    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    WriteFile(file, &fh, sizeof(fh), &written, nullptr);
    WriteFile(file, &ih, sizeof(ih), &written, nullptr);

    const auto* src = static_cast<const BYTE*>(bits);
    BYTE* row = new BYTE[rowSize];

    for (int y = h - 1; y >= 0; --y) {
        const BYTE* line = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int x = 0; x < w; ++x) {
            row[x * 3 + 0] = line[x * 4 + 0];
            row[x * 3 + 1] = line[x * 4 + 1];
            row[x * 3 + 2] = line[x * 4 + 2];
        }
        for (int x = w * 3; x < rowSize; ++x) {
            row[x] = 0;
        }
        WriteFile(file, row, static_cast<DWORD>(rowSize), &written, nullptr);
    }

    delete[] row;
    CloseHandle(file);
    return true;
}

} // namespace

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Probe probe;
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&probe));
    if (probe.hwnd == nullptr) {
        printf("未找到悬浮窗，请先启动程序\n");
        return 1;
    }

    RECT r {};
    GetWindowRect(probe.hwnd, &r);
    const int w = r.right - r.left;
    const int h = r.bottom - r.top;
    printf("窗口位置=(%ld,%ld) 尺寸=%dx%d\n", r.left, r.top, w, h);

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        printf("创建离屏位图失败\n");
        ReleaseDC(nullptr, screen);
        DeleteDC(mem);
        return 1;
    }

    HGDIOBJ old = SelectObject(mem, dib);
    BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY);

    // 输出到当前工作目录，避免在源码中硬编码含中文的绝对路径
    if (SaveBmp(L"screenshot.bmp", bits, w, h, w * 4)) {
        printf("已保存截图: screenshot.bmp\n");
    } else {
        printf("保存截图失败\n");
    }

    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return 0;
}
