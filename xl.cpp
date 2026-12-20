#define _UNICODE
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <vterm.h>
#include <windows.h>
#include <windowsx.h>
#include "fallback.hpp"
Fallback fallbackFonts;
using namespace std;
using Cell = VTermScreenCell;
using Line = vector<Cell>;
HWND win, finder;
HFONT font, ui;
int cw, ch, top, pad, cols, rows, zoom = 17, dpi, active, first, tabW;
constexpr UINT output = WM_APP + 1;
const COLORREF white = RGB(255, 255, 255);
int px(int n) { return MulDiv(n, dpi, 96); }
void refresh() { InvalidateRect(win, nullptr, FALSE); }
bool down(int k) { return GetKeyState(k) < 0; }
wstring glyph(const Cell &c) {
  wstring s;
  for (auto u : c.chars) {
    if (!u || u > 0x10ffff)
      break;
    if (u >= 65536) {
      u -= 65536;
      s += wchar_t(0xd800 + (u >> 10));
      u = 0xdc00 + (u & 1023);
    }
    s += wchar_t(u);
  }
  return s;
}
wstring executable(bool cmd) {
  wchar_t buf[32768];
  GetSystemDirectoryW(buf, 32768);
  wstring sys = buf;
  if (cmd)
    return sys + L"\\cmd.exe";
  GetEnvironmentVariableW(L"PATH", buf, 32768);
  wchar_t full[32768];
  if (SearchPathW(buf, L"pwsh.exe", nullptr, 32768, full, nullptr))
    return full;
  ExpandEnvironmentStringsW(
      L"%USERPROFILE%\\.cache\\codex-runtimes\\codex-primary-"
      L"runtime\\dependencies\\native\\powershell\\pwsh.exe",
      buf, 32768);
  if (GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES)
    return buf;
  return sys + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}
struct Channel {
  mutex m;
  condition_variable cv;
  string incoming, outgoing;
  bool stop = false, done = false;
};
struct Session {
  shared_ptr<Channel> pipe = make_shared<Channel>();
  HPCON console = nullptr;
  HANDLE process = nullptr;
  VTerm *vt = vterm_new(rows, cols);
  VTermScreen *screen;
  VTermScreenCallbacks callbacks{};
  VTermStateFallbacks fallback{};
  bool tracksSize = false;
  int pending = 0, frames = 0;
  void checkResize() {
    if (!pending)
      return;
    if (ended || frames > 1) {
      pending = 0;
      return;
    }
    // Some MSYS applications occasionally miss WINDOW_BUFFER_SIZE_EVENT.
    // Re-notify only after a single host repaint and no size query.
    if (frames == 1) {
      ResizePseudoConsole(console, {SHORT(cols + 1), SHORT(rows)});
      ResizePseudoConsole(console, {SHORT(cols), SHORT(rows)});
    }
    pending--;
    frames = 0;
  }
  struct Past {
    shared_ptr<Line> line;
    int start;
  };
  deque<Past> history;
  void wrap(shared_ptr<Line> line, int width) {
    int end = line->size();
    while (end > 0 && !(*line)[end - 1].chars[0])
      end--;
    for (int start = 0;;) {
      history.push_back({line, start});
      if (history.size() > 30000)
        history.pop_front();
      if (start + width >= end)
        break;
      start += width;
      if ((*line)[start].chars[0] == UINT32_MAX)
        start--;
    }
  }
  void rewrap() {
    deque<Past> old;
    old.swap(history);
    shared_ptr<Line> last;
    for (auto &p : old)
      if (last != p.line) {
        last = p.line;
        wrap(last, cols);
      }
  }
  bool cursor = true, alt = false, mouse = false, ended = false;
  int offset = 0, a = -1, b = -1;
  wstring label;
  void send(string s) {
    lock_guard lock(pipe->m);
    if (!ended) {
      pipe->outgoing += s;
      pipe->cv.notify_one();
    }
  }
  void setup() {
    vterm_set_utf8(vt, 1);
    screen = vterm_obtain_screen(vt);
    vterm_screen_enable_altscreen(screen, true);
    vterm_screen_enable_reflow(screen, true);
    callbacks.settermprop = [](VTermProp p, VTermValue *v, void *u) {
      auto &t = *(Session *)u;
      if (p == VTERM_PROP_CURSORVISIBLE)
        t.cursor = v->boolean;
      if (p == VTERM_PROP_ALTSCREEN) {
        t.alt = v->boolean;
        t.offset = 0;
        t.a = -1;
      }
      if (p == VTERM_PROP_MOUSE)
        t.mouse = v->number != 0;
      return 1;
    };
    callbacks.sb_pushline = [](int n, const Cell *c, void *u) {
      auto &t = *(Session *)u;
      t.wrap(make_shared<Line>(c, c + n), n);
      if (t.history.size() > 30000)
        t.history.pop_front();
      if (t.offset)
        t.offset = min(t.offset + 1, int(t.history.size()));
      return 1;
    };
    callbacks.sb_clear = [](void *u) {
      auto &t = *(Session *)u;
      t.history.clear();
      t.offset = 0;
      return 1;
    };
    vterm_screen_set_callbacks(screen, &callbacks, this);
    vterm_output_set_callback(
        vt,
        [](const char *s, size_t n, void *u) {
          ((Session *)u)->send(string(s, n));
        },
        this);
    VTermColor fg, bg;
    vterm_color_rgb(&fg, 255, 255, 255);
    vterm_color_rgb(&bg, 0, 0, 0);
    vterm_screen_set_default_colors(screen, &fg, &bg);
    vterm_screen_reset(screen, 1);
    fallback.csi = [](const char *leader, const long args[], int n,
                      const char *intermed, char op, void *u) {
      if (leader || intermed || op != 't' || n != 1)
        return 0;
      auto &t = *(Session *)u;
      auto report = [&](int code, int height, int width) {
        t.send("\x1b[" + to_string(code) + ";" + to_string(height) + ";" +
               to_string(width) + "t");
      };
      switch (args[0]) {
      case 14:
        report(4, ch * rows, cw * cols);
        break;
      case 16:
        report(6, ch, cw);
        break;
      case 18:
        report(8, rows, cols);
        break;
      default:
        return 0;
      }
      t.tracksSize = true;
      t.pending = 0;
      return 1;
    };
    vterm_screen_set_unrecognised_fallbacks(screen, &fallback, this);
  }
  bool start(bool cmd) {
    setup();
    label = cmd ? L"CMD" : L"PowerShell";
    HANDLE r = nullptr, w = nullptr, in = nullptr, out = nullptr;
    if (!CreatePipe(&in, &w, nullptr, 0) || !CreatePipe(&r, &out, nullptr, 0)) {
      for (auto h : {r, w, in, out})
        if (h)
          CloseHandle(h);
      return false;
    }
    HRESULT hr =
        CreatePseudoConsole({SHORT(cols), SHORT(rows)}, in, out, 0, &console);
    CloseHandle(in);
    CloseHandle(out);
    if (FAILED(hr)) {
      CloseHandle(r);
      CloseHandle(w);
      return false;
    }
    auto p = pipe;
    thread([p, r, h = win] {
      char data[32768];
      DWORD n;
      while (ReadFile(r, data, sizeof(data), &n, nullptr) && n) {
        bool notify;
        {
          lock_guard lock(p->m);
          notify = p->incoming.empty();
          p->incoming.append(data, n);
        }
        if (notify)
          PostMessage(h, output, 0, 0);
      }
      CloseHandle(r);
      {
        lock_guard lock(p->m);
        p->done = true;
      }
      PostMessage(h, output, 0, 0);
    }).detach();
    thread([p, w] {
      for (;;) {
        string data;
        {
          unique_lock lock(p->m);
          p->cv.wait(lock, [&] { return p->stop || !p->outgoing.empty(); });
          if (p->stop)
            break;
          data.swap(p->outgoing);
        }
        DWORD n;
        for (size_t i = 0; i < data.size(); i += n)
          if (!WriteFile(w, data.data() + i, DWORD(data.size() - i), &n,
                         nullptr) ||
              !n)
            break;
      }
      CloseHandle(w);
    }).detach();
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    vector<BYTE> mem(bytes);
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes))
      return false;
    PROCESS_INFORMATION pi{};
    auto exe = executable(cmd),
         line = L"\"" + exe + (cmd ? L"\" /D" : L"\" -NoLogo");
    bool ok = UpdateProcThreadAttribute(
                  si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                  console, sizeof(console), nullptr, nullptr) &&
              CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE,
                             EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                             &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(si.lpAttributeList);
    if (ok) {
      CloseHandle(pi.hThread);
      process = pi.hProcess;
    }
    return ok;
  }
  ~Session() {
    {
      lock_guard lock(pipe->m);
      pipe->stop = true;
      pipe->cv.notify_all();
    }
    if (console)
      ClosePseudoConsole(console);
    if (process)
      CloseHandle(process);
    vterm_free(vt);
  }
  void consume() {
    string s;
    bool done;
    {
      lock_guard lock(pipe->m);
      s.swap(pipe->incoming);
      done = pipe->done;
    }

    if (!s.empty()) {
      if (pending)
        frames++;
      if (s.find("\x1b[23;2t") != string::npos) {
        tracksSize = false;
        pending = 0;
      }
      vterm_input_write(vt, s.data(), s.size());
      vterm_screen_flush_damage(screen);
    }
    if (done && !ended) {
      ended = true;
      label += L" • exit";
      cursor = false;
    }
  }
  void resize() {
    consume();
    if (!ended &&
        FAILED(ResizePseudoConsole(console, {SHORT(cols), SHORT(rows)})))
      label = L"Resize error";
    if (tracksSize) {
      pending = 2;
      frames = 0;
      SetTimer(win, 3, 500, nullptr);
    }
    vterm_set_size(vt, rows, cols);
    rewrap();
    a = -1;
    offset = 0;
  }
  Cell cell(int y, int x) {
    Cell c{};
    if (y >= 0)
      vterm_screen_get_cell(screen, {y, x}, &c);
    else if (int(history.size()) + y >= 0) {
      auto &line = history[int(history.size()) + y];
      int i = x + line.start;
      if (i < int(line.line->size())) {
        c = (*line.line)[i];
        if (c.width == 2 && x == cols - 1)
          c = {};
      }
    }
    return c;
  }
  wstring line(int y, int left, int right) {
    wstring s;
    for (int i = left; i <= right; i++) {
      auto c = cell(y, i);
      if (c.chars[0] == UINT32_MAX)
        continue;
      s += c.chars[0] ? glyph(c) : L" ";
    }
    while (!s.empty() && s.back() == L' ')
      s.pop_back();
    return s;
  }
};
vector<unique_ptr<Session>> tabs;
Session &current() { return *tabs[active]; }
void layout() {
  RECT r;
  GetClientRect(win, &r);
  if (IsIconic(win) || !r.right || !r.bottom)
    return;
  int x = max(2, (int(r.right) - 2 * pad) / cw),
      y = max(2, (int(r.bottom) - top - 2 * pad) / ch);
  if (cols != x || rows != y) {
    cols = x;
    rows = y;
    for (auto &t : tabs)
      t->resize();
  }
  int count = max(1, (int(r.right) - px(105)) / tabW);
  first = clamp(first, max(0, active - count + 1), active);
  first = min(first, max(0, int(tabs.size()) - count));
  refresh();
}
void fonts() {
  dpi = GetDpiForWindow(win);
  top = px(35);
  pad = px(5);
  tabW = px(144);
  DeleteObject(font);
  DeleteObject(ui);
  fallbackFonts.reset(px(zoom));
  font = CreateFontW(-px(zoom), 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                     CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
  ui = CreateFontW(-px(14), 0, 0, 0, 500, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                   DEFAULT_QUALITY, 0, L"Segoe UI");
  HDC dc = GetDC(win);
  auto old = SelectObject(dc, font);
  TEXTMETRIC tm;
  GetTextMetrics(dc, &tm);
  cw = tm.tmAveCharWidth;
  ch = tm.tmHeight + tm.tmExternalLeading;
  SelectObject(dc, old);
  ReleaseDC(win, dc);
  layout();
}
void add(bool cmd) {
  auto t = make_unique<Session>();
  if (!t->start(cmd)) {
    MessageBox(win, L"Не удалось запустить оболочку", L"XLTer", MB_ICONERROR);
    if (tabs.empty())
      PostQuitMessage(1);
    return;
  }
  active = tabs.size();
  tabs.push_back(move(t));
  layout();
}
void removeTab(int i) {
  tabs.erase(tabs.begin() + i);
  if (tabs.empty()) {
    DestroyWindow(win);
    return;
  }
  if (active > i || active == int(tabs.size()))
    active--;
  layout();
}

void fill(HDC dc, RECT r, COLORREF color) {
  SetDCBrushColor(dc, color);
  FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
COLORREF color(Session &t, VTermColor c) {
  if (VTERM_COLOR_IS_DEFAULT_FG(&c))
    return white;
  if (VTERM_COLOR_IS_DEFAULT_BG(&c))
    return 0;
  vterm_screen_convert_color_to_rgb(t.screen, &c);
  return RGB(c.rgb.red, c.rgb.green, c.rgb.blue);
}
// Unicode Block Elements. Use shared integer edges even on odd-sized cells.
void drawBlock(HDC dc, RECT r, unsigned u, COLORREF fg, COLORREF bg) {
  auto x = [&](int i) { return r.left + (r.right - r.left) * i / 8; };
  auto y = [&](int i) { return r.top + (r.bottom - r.top) * i / 8; };
  if (u == 0x2580)
    fill(dc, {r.left, r.top, r.right, y(4)}, fg);
  else if (u <= 0x2588)
    fill(dc, {r.left, y(0x2588 - u), r.right, r.bottom}, fg);
  else if (u <= 0x258f)
    fill(dc, {r.left, r.top, x(0x2590 - u), r.bottom}, fg);
  else if (u == 0x2590)
    fill(dc, {x(4), r.top, r.right, r.bottom}, fg);
  else if (u <= 0x2593) {
    int k = u - 0x2590;
    auto mix = [&](int a, int b) { return (a * k + b * (4 - k) + 2) / 4; };
    fill(dc, r,
         RGB(mix(GetRValue(fg), GetRValue(bg)),
             mix(GetGValue(fg), GetGValue(bg)),
             mix(GetBValue(fg), GetBValue(bg))));
  } else if (u == 0x2594)
    fill(dc, {r.left, r.top, r.right, y(1)}, fg);
  else if (u == 0x2595)
    fill(dc, {x(7), r.top, r.right, r.bottom}, fg);
  else {
    // Bits in reading order: upper left, upper right, lower left, lower right.
    constexpr unsigned quadrants[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
    unsigned mask = quadrants[u - 0x2596];
    for (int i = 0; i < 4; i++)
      if (mask & (1u << i)) {
        int a = (i % 2) * 4, b = (i / 2) * 4;
        fill(dc, {x(a), y(b), x(a + 4), y(b + 4)}, fg);
      }
  }
}
void draw(HDC dc, RECT area) {
  fill(dc, area, 0);
  fill(dc, {0, 0, area.right, top}, RGB(22, 22, 22));
  SelectObject(dc, ui);
  SetBkMode(dc, TRANSPARENT);
  auto text = [&](int x, int w, wstring str, COLORREF fg) {
    RECT r{x, 0, x + w, top};
    SetTextColor(dc, fg);
    DrawText(dc, str.c_str(), -1, &r,
             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
  };
  for (int i = first; i < int(tabs.size()); i++) {
    int x = (i - first) * tabW;
    if (x + tabW > area.right - px(105))
      break;
    if (i == active) {
      fill(dc, {x, 0, x + tabW, top}, RGB(46, 46, 46));
      fill(dc, {x, top - px(2), x + tabW, top}, white);
    }
    text(x, tabW - px(25), tabs[i]->label, i == active ? white : 0xaaaaaa);
    text(x + tabW - px(25), px(25), L"×", 0xbbbbbb);
  }
  text(area.right - px(105), px(40), L"＋", white);
  text(area.right - px(65), px(65), L"CMD", white);
  if (tabs.empty())
    return;
  auto &t = current();
  SelectObject(dc, font);
  int left = min(t.a, t.b), right = max(t.a, t.b);
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < cols; x++) {
      Cell c = t.cell(y - t.offset, x);
      if (c.chars[0] == UINT32_MAX)
        continue;
      int n = x + y * cols;
      COLORREF fg = color(t, c.fg), bg = color(t, c.bg);
      if (c.attrs.reverse)
        swap(fg, bg);
      if (t.a >= 0 && left <= n && n <= right) {
        bg = RGB(54, 85, 125);
        fg = white;
      }
      int l = pad + x * cw, h = top + pad + y * ch;
      RECT r{l, h, l + min(cols - x, max(1, int(c.width))) * cw, h + ch};
      if (bg)
        fill(dc, r, bg);
      if (!c.attrs.conceal && c.chars[0] >= 0x2580 && c.chars[0] <= 0x259f)
        drawBlock(dc, r, c.chars[0], fg, bg);
      else if (c.chars[0] && !c.attrs.conceal) {
        auto s = glyph(c);
        if (!fallbackFonts.add(dc, r, s, fg, c.attrs.bold)) {
          SetTextColor(dc, fg);
          ExtTextOut(dc, l, h, ETO_CLIPPED, &r, s.data(), s.size(), nullptr);
          if (c.attrs.bold)
            ExtTextOut(dc, l + 1, h, ETO_CLIPPED, &r, s.data(), s.size(),
                       nullptr);
        }
      }
      if (c.attrs.underline)
        fill(dc, {l, h + ch - 2, r.right, h + ch - 1}, fg);
      if (c.attrs.strike)
        fill(dc, {l, h + ch / 2, r.right, h + ch / 2 + 1}, fg);
    }
  fallbackFonts.flush(dc, area);
  if (!t.offset && t.cursor && GetFocus() == win) {
    VTermPos p;
    vterm_state_get_cursorpos(vterm_obtain_state(t.vt), &p);
    int x = pad + p.col * cw, y = top + pad + (p.row + 1) * ch;
    PatBlt(dc, x, y - px(2), cw, px(2), DSTINVERT);
  }
}
void paint() {
  PAINTSTRUCT ps;
  HDC out = BeginPaint(win, &ps);
  RECT r;
  GetClientRect(win, &r);
  HDC dc = CreateCompatibleDC(out);
  int width = max(int(r.right), cols * cw + 2 * pad),
      height = max(int(r.bottom), rows * ch + top + 2 * pad);
  auto bmp = CreateCompatibleBitmap(out, width, height);
  auto old = SelectObject(dc, bmp);
  draw(dc, {0, 0, width, height});
  if (width == r.right && height == r.bottom)
    BitBlt(out, 0, 0, width, height, dc, 0, 0, SRCCOPY);
  else {
    SetStretchBltMode(out, HALFTONE);
    SetBrushOrgEx(out, 0, 0, nullptr);
    StretchBlt(out, 0, 0, r.right, r.bottom, dc, 0, 0, width, height, SRCCOPY);
  }
  SelectObject(dc, old);
  DeleteObject(bmp);
  DeleteDC(dc);
  EndPaint(win, &ps);
}
void copyText(Session &t) {
  if (t.a < 0 || !OpenClipboard(win))
    return;
  wstring s;
  int l = min(t.a, t.b), r = max(t.a, t.b);
  for (int y = l / cols; y <= r / cols; y++) {
    if (y > l / cols)
      s += L"\r\n";
    s +=
        t.line(y - t.offset, max(0, l - y * cols), min(cols - 1, r - y * cols));
  }
  auto size = (s.size() + 1) * sizeof(wchar_t);
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, size);
  if (h) {
    auto ptr = GlobalLock(h);
    if (ptr) {
      memcpy(ptr, s.c_str(), size);
      GlobalUnlock(h);
      EmptyClipboard();
      if (SetClipboardData(CF_UNICODETEXT, h))
        h = nullptr;
    }
    if (h)
      GlobalFree(h);
  }
  CloseClipboard();
}
void paste(Session &t) {
  if (!OpenClipboard(win))
    return;
  auto h = GetClipboardData(CF_UNICODETEXT);
  if (h)
    if (auto s = (wchar_t *)GlobalLock(h)) {
      string str(
          WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr),
          0);
      WideCharToMultiByte(CP_UTF8, 0, s, -1, str.data(), str.size(), nullptr,
                          nullptr);
      if (!str.empty())
        str.pop_back();
      for (size_t i = 0; (i = str.find("\r\n", i)) != string::npos;)
        str.erase(i + 1, 1);
      replace(str.begin(), str.end(), '\n', '\r');
      vterm_keyboard_start_paste(t.vt);
      t.send(move(str));
      vterm_keyboard_end_paste(t.vt);
      GlobalUnlock(h);
    }
  CloseClipboard();
  t.offset = 0;
  refresh();
}
FINDREPLACE fr{};
wchar_t query[256];
UINT findMsg;
void findText(Session &t) {
  int count = t.alt ? 0 : int(t.history.size()), total = rows + count;
  int dir = (fr.Flags & FR_DOWN) ? 1 : -1;
  int from = t.a < 0 ? (dir > 0 ? -count - 1 : rows) : t.a / cols - t.offset;
  for (int i = 1; i <= total; i++) {
    int y = (from + count + dir * i + total * 2) % total - count;
    auto s = t.line(y, 0, cols - 1);
    int at = FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,
                             FIND_FROMSTART | NORM_IGNORECASE, s.c_str(), -1,
                             query, -1, nullptr, nullptr, nullptr, 0);
    if (at < 0)
      continue;
    t.offset = clamp(rows / 2 - y, 0, count);
    t.a = (y + t.offset) * cols + at;
    t.b = min((y + t.offset + 1) * cols - 1, t.a + int(wcslen(query)) - 1);
    refresh();
    return;
  }
  MessageBeep(0);
}
bool key(WPARAM k) {
  bool ctrl = down(VK_CONTROL), shift = down(VK_SHIFT), alt = down(VK_MENU);
  if (ctrl && k == VK_TAB) {
    active = (active + (shift ? -1 : 1) + tabs.size()) % tabs.size();
    layout();
    return true;
  }
  if (ctrl && shift && k == 'T') {
    add(false);
    return true;
  }
  if (ctrl && shift && k == 'W') {
    removeTab(active);
    return true;
  }
  auto &t = current();
  if (ctrl && shift && k == 'C') {
    copyText(t);
    return true;
  }
  if (ctrl && shift && k == 'V') {
    paste(t);
    return true;
  }
  if (ctrl && shift && k == 'F') {
    if (finder)
      SetForegroundWindow(finder);
    else {
      fr.lStructSize = sizeof(fr);
      fr.hwndOwner = win;
      fr.lpstrFindWhat = query;
      fr.wFindWhatLen = 256;
      fr.Flags = FR_HIDEWHOLEWORD | FR_HIDEMATCHCASE;
      finder = FindText(&fr);
    }
    return true;
  }
  if (ctrl && (k == VK_OEM_PLUS || k == VK_OEM_MINUS || k == '0' ||
               k == VK_ADD || k == VK_SUBTRACT)) {
    zoom = k == '0' ? 17
                    : clamp(zoom + ((k == VK_ADD || k == VK_OEM_PLUS) ? 1 : -1),
                            10, 34);
    fonts();
    return true;
  }
  if (shift && !t.alt && (k == VK_PRIOR || k == VK_NEXT)) {
    t.offset = clamp(t.offset + (k == VK_PRIOR ? rows : -rows), 0,
                     int(t.history.size()));
    t.a = -1;
    refresh();
    return true;
  }
  VTermKey v = VTERM_KEY_NONE;
  switch (k) {
  case VK_LEFT:
    v = VTERM_KEY_LEFT;
    break;
  case VK_RIGHT:
    v = VTERM_KEY_RIGHT;
    break;
  case VK_UP:
    v = VTERM_KEY_UP;
    break;
  case VK_DOWN:
    v = VTERM_KEY_DOWN;
    break;
  case VK_HOME:
    v = VTERM_KEY_HOME;
    break;
  case VK_END:
    v = VTERM_KEY_END;
    break;
  case VK_PRIOR:
    v = VTERM_KEY_PAGEUP;
    break;
  case VK_NEXT:
    v = VTERM_KEY_PAGEDOWN;
    break;
  case VK_INSERT:
    v = VTERM_KEY_INS;
    break;
  case VK_DELETE:
    v = VTERM_KEY_DEL;
    break;
  case VK_TAB:
    v = VTERM_KEY_TAB;
    break;
  case VK_ESCAPE:
    v = VTERM_KEY_ESCAPE;
    break;
  case VK_BACK:
    t.send(ctrl ? "\x7f" : "\b");
    t.offset = 0;
    refresh();
    return true;
  default:
    if (k >= VK_F1 && k <= VK_F12)
      v = VTermKey(VTERM_KEY_FUNCTION(k - VK_F1 + 1));
    else
      return false;
  }
  t.offset = 0;
  t.a = -1;
  refresh();
  vterm_keyboard_key(t.vt, v, VTermModifier(shift + alt * 2 + ctrl * 4));
  return true;
}
void pointer(UINT msg, WPARAM w, LPARAM l) {
  POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
  if (msg == WM_MOUSEWHEEL)
    ScreenToClient(win, &p);
  if (msg == WM_LBUTTONDOWN && p.y < top) {
    RECT r;
    GetClientRect(win, &r);
    if (p.x >= r.right - px(105)) {
      add(p.x >= r.right - px(65));
      return;
    }
    int i = first + p.x / tabW;
    if (i < int(tabs.size()) && (i - first + 1) * tabW <= r.right - px(105)) {
      if (p.x % tabW >= tabW - px(25))
        removeTab(i);
      else {
        active = i;
        layout();
      }
    }
    return;
  }
  auto &t = current();
  int x = clamp((int(p.x) - pad) / cw, 0, cols - 1),
      y = clamp((int(p.y) - pad - top) / ch, 0, rows - 1);
  int pos = y * cols + x;
  if (msg == WM_LBUTTONDOWN)
    SetCapture(win);
  if (msg == WM_LBUTTONUP)
    ReleaseCapture();
  if (t.mouse && !down(VK_SHIFT)) {
    vterm_mouse_move(t.vt, y, x, VTERM_MOD_NONE);
    if (msg != WM_MOUSEMOVE)
      vterm_mouse_button(
          t.vt,
          msg == WM_MOUSEWHEEL ? (GET_WHEEL_DELTA_WPARAM(w) > 0 ? 4 : 5) : 1,
          msg != WM_LBUTTONUP, VTERM_MOD_NONE);
    return;
  }
  if (msg == WM_MOUSEWHEEL) {
    int step = GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1;
    if (t.alt)
      vterm_keyboard_key(t.vt, step > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN,
                         VTERM_MOD_NONE);
    else
      t.offset = clamp(t.offset + step * 3, 0, int(t.history.size()));
    t.a = -1;
  } else if (msg == WM_LBUTTONDOWN)
    t.a = t.b = pos;
  else if (msg == WM_MOUSEMOVE && GetCapture() == win)
    t.b = pos;
  else if (msg == WM_LBUTTONUP && t.a == t.b)
    t.a = -1;
  else
    return;
  refresh();
}

#ifdef XL_TEST
#include "test.hpp"
#endif
LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_CREATE) {
    win = h;
    fonts();
    add(false);
    return 0;
  }
  if (m == WM_GETMINMAXINFO) {
    ((MINMAXINFO *)l)->ptMinTrackSize = {MulDiv(410, GetDpiForWindow(h), 96),
                                         MulDiv(240, GetDpiForWindow(h), 96)};
    return 0;
  }
  if (m == WM_DESTROY) {
    PostQuitMessage(0);
    return 0;
  }
  if (m == WM_CLOSE && tabs.size() > 1 &&
      MessageBox(h, L"Завершить все сеансы?", L"XLTer",
                 MB_YESNO | MB_DEFBUTTON2) != IDYES)
    return 0;
  if (!tabs.empty()) {
    if (m == WM_TIMER && w == 3) {
      KillTimer(h, 3);
      for (auto &t : tabs) {
        t->consume();
        t->checkResize();
        if (t->pending)
          SetTimer(h, 3, 500, nullptr);
      }
      return 0;
    }
    if (m == findMsg) {
      if (fr.Flags & FR_DIALOGTERM)
        finder = nullptr;
      else if (fr.Flags & FR_FINDNEXT)
        findText(current());
      return 0;
    }
    switch (m) {
#ifdef XL_TEST
    case WM_TIMER:
      if (w == 1) {
        test();
        return 0;
      }
      KillTimer(h, 2);
      layout();
      return 0;
#endif
    case WM_DPICHANGED: {
      auto r = (RECT *)l;
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left,
                   r->bottom - r->top, SWP_NOZORDER);
      fonts();
      return 0;
    }
#ifndef XL_TEST
    case WM_TIMER:
      KillTimer(h, 2);
      layout();
      return 0;
#endif
    case WM_SIZE:
      if (w != SIZE_MINIMIZED) {
        SetTimer(h, 2, 85, nullptr);
        refresh();
      }
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      paint();
      return 0;
    case WM_KILLFOCUS:
    case WM_SETFOCUS:
      refresh();
      return 0;
    case output:
      for (auto &t : tabs)
        t->consume();
      refresh();
      return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE:
    case WM_MOUSEWHEEL:
      pointer(m, w, l);
      return 0;
    case WM_CHAR:
    case WM_SYSCHAR: {
      auto &t = current();
      t.offset = 0;
      t.a = -1;
      refresh();
      static unsigned high = 0;
      if (w >= 0xd800 && w <= 0xdbff) {
        high = w;
        return 0;
      }
      if (w >= 0xdc00 && w <= 0xdfff && high)
        w = 65536 + ((high - 0xd800) << 10) + (w - 0xdc00);
      high = 0;
      if (w < 32)
        t.send(string(1, char(w)));
      else
        vterm_keyboard_unichar(
            t.vt, w, m == WM_SYSCHAR ? VTERM_MOD_ALT : VTERM_MOD_NONE);
      return 0;
    }
    }
  }
  return DefWindowProc(h, m, w, l);
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  SetEnvironmentVariable(L"NO_COLOR", nullptr);
  SetEnvironmentVariable(L"TERM", L"xterm-256color");
  SetEnvironmentVariable(L"COLORTERM", L"truecolor");
  findMsg = RegisterWindowMessage(FINDMSGSTRING);
  WNDCLASS wc{};
  wc.hInstance = instance;
  wc.lpszClassName = L"XLTerNative";
  wc.lpfnWndProc = proc;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
  RegisterClass(&wc);
  if (!CreateWindow(wc.lpszClassName, L"XLTer", WS_OVERLAPPEDWINDOW,
                    CW_USEDEFAULT, CW_USEDEFAULT, 1080, 690, nullptr, nullptr,
                    instance, nullptr))
    return 1;
  ShowWindow(win, show);
#ifdef XL_TEST
  SetTimer(win, 1, 100, nullptr);
#endif
  MSG msg{};
  while (GetMessage(&msg, nullptr, 0, 0) > 0) {
    if (finder && IsDialogMessage(finder, &msg))
      continue;
    if (msg.hwnd == win && msg.message == WM_KEYDOWN && !tabs.empty() &&
        key(msg.wParam))
      continue;
    TranslateMessage(&msg);
    DispatchMessage(&msg);
  }
  tabs.clear();
  DeleteObject(font);
  DeleteObject(ui);
  return int(msg.wParam);
}
