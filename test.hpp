#ifdef XL_LOGO
void test() {
  static int tick = 0;
  ++tick;
#ifdef XL_SYMBOLS
  if (tick == 8)
    current().send("Write-Host 'Привет  ❯ ⏵⏵  ✓ ✗ ✦ ⌘ ⚡ ⚙  ⠋⠙⠹⠸  → ↳'\r");
  if (tick == 18)
    current().send("node -e 'console.log(\"❯ ⏵⏵  ★ ☆ ✔ ✘ ⏳ 🚀 😀  ABC\")'\r");
#else
  if (tick == 8)
    current().send("claude\r");
#endif
  if (tick != 65)
    return;
  ofstream info("build/glyphs.txt");
  RECT client;
  GetClientRect(win, &client);

  for (int y = 0; y < rows; y++) {
    for (int x = 0; x < cols; x++) {
      auto u = current().cell(y, x).chars[0];
      if (u > 127 && u != 0x2500)
        info << hex << u << " ";
    }
    info << endl;
  }
  HDC dc = CreateCompatibleDC(nullptr);
  BITMAPINFO bi{};
  auto &b = bi.bmiHeader;
  b.biSize = sizeof(b);
  b.biWidth = client.right;
  b.biHeight = client.bottom;
  b.biBitCount = 32;
  b.biPlanes = 1;
  void *bits;
  auto bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  auto old = SelectObject(dc, bmp);
  draw(dc, client);
  GdiFlush();
  BITMAPFILEHEADER header{};
  header.bfType = 0x4d42;
  header.bfOffBits = sizeof(header) + sizeof(b);
  header.bfSize = header.bfOffBits + client.right * client.bottom * 4;
  ofstream image("build/logo.bmp", ios::binary);
  image.write((char *)&header, sizeof(header))
      .write((char *)&b, sizeof(b))
      .write((char *)bits, client.right * client.bottom * 4);
  SelectObject(dc, old);
  DeleteObject(bmp);
  DeleteDC(dc);
  PostQuitMessage(0);
}
#else

void test() {
  static ofstream log("result.txt");
  static int step = 0;
  static int failures = 0, ticks = 0;
  ticks++;
  if (ticks < 4)
    return;
  RECT client;
  GetClientRect(win, &client);
  bool ok = cols * cw + 2 * pad <= client.right &&
            rows * ch + 2 * pad + top <= client.bottom;
  for (auto &t : tabs) {
    int x, y;
    vterm_get_size(t->vt, &y, &x);
    VTermPos pos;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt), &pos);
    ok = ok && x == cols && y == rows && pos.row >= 0 && pos.row < rows &&
         pos.col >= 0 && pos.col < cols;
  }
  auto has = [](int i, int y, wstring needle) {
    return tabs.at(i)->line(y, 0, cols - 1).find(needle) != wstring::npos;
  };
  if (step == 0)
    ok = ok && has(0, 0, L"PS ");
  if (step == 1)
    ok = ok && has(0, 1, L"XL_PS_OK");
  if (step == 2)
    ok = ok && has(1, 4, L"XL_CMD_OK");
  if (step >= 3 && step <= 10) {
    ok = ok && has(0, rows - 1, step == 3 ? L"xl.cpp" : L":") &&
         has(1, rows - 1, step < 10 ? L"Top" : L"Bot");
    if (step < 10)
      ok = ok && has(1, 0, L"#define") && has(0, 0, L"#define");
  }
  if (step == 11) {
    for (int i = 0; i < 2; i++) {
      VTermPos pos;
      auto &t = *tabs[i];
      vterm_state_get_cursorpos(vterm_obtain_state(t.vt), &pos);
      ok = ok && has(i, pos.row, L">") && t.cursor;
    }
  }
  if (step == 12) {
    auto &t = *tabs[1];
    wstring out;
    for (int y = 0; y < rows; y++)
      out += t.line(y, 0, cols - 1);
    ok = ok && out.find(wstring(120, L'X') + L"END") != wstring::npos;
  }
  if (step == 13) {
    auto &t = *tabs[1];
    wstring out;
    for (int y = -int(t.history.size()); y < rows; y++)
      out += t.line(y, 0, cols - 1);
    ok = ok && out.find(wstring(120, L'X') + L"END") != wstring::npos;
  }
  if (step == 14) {
    auto &t = *tabs[0];
    ok = false;
    for (int y = 0; y < rows; y++) {
      if (t.line(y, 0, cols - 1) != L"RGB256GREYOK")
        continue;
      auto fg = [&](int x) { return color(t, t.cell(y, x).fg); };
      auto bg = [&](int x) { return color(t, t.cell(y, x).bg); };
      ok = fg(0) == RGB(17, 129, 241) && bg(0) == RGB(60, 20, 80) &&
           fg(3) == RGB(255, 135, 0) && fg(6) == RGB(128, 128, 128) &&
           fg(10) == white && bg(10) == 0;
      if (ok || ticks == 65)
        log << "RGB fg/bg, cube, grey, reset " << hex << fg(0) << " " << bg(0)
            << " " << fg(3) << " " << fg(6) << " " << fg(10) << " " << bg(10)
            << dec << endl;
    }
  }
  if (step == 15) {
    auto &t = *tabs[0];
    ok = false;
    for (int y = 0; y < rows; y++) {
      if (t.line(y, 0, cols - 1) == L"NODE_COLOR") {
        auto c = t.cell(y, 0);
        ok = color(t, c.fg) != white && color(t, c.fg) != 0;
      }
    }
  }
  if (!ok && ticks < 65)
    return;
  if (!ok)
    failures++;
  if (step == 4 || step == 12) {
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    auto &b = bi.bmiHeader;
    b.biSize = sizeof(b);
    b.biWidth = client.right;
    b.biHeight = client.bottom;
    b.biBitCount = 32;
    b.biPlanes = 1;
    void *bits;
    auto bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    auto old = SelectObject(dc, bmp);
    draw(dc, client);
    GdiFlush();
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(b);
    header.bfSize = header.bfOffBits + client.right * client.bottom * 4;
    ofstream image(step == 4 ? "build/vim.bmp" : "build/cmd.bmp", ios::binary);
    image.write((char *)&header, sizeof(header))
        .write((char *)&b, sizeof(b))
        .write((char *)bits, client.right * client.bottom * 4);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
  }
  log << (ok ? "PASS " : "FAIL ") << ticks * 100 << " ms " << endl;
  ticks = 0;
  log << "step " << step << " " << cols << "x" << rows << " cell " << cw << "x"
      << ch << endl;
  for (auto &t : tabs) {
    VTermPos pos;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt), &pos);
    log << "cursor " << pos.col << "," << pos.row << " alt " << t->alt << endl;
    for (int y = 0; y < rows; y++) {
      auto s = t->line(y, 0, cols - 1);
      if (s.empty())
        continue;
      log << y << ": ";
      for (auto c : s)
        log << char(c < 128 ? c : '?');
      log << endl;
    }
  }
  switch (step++) {
  case 0:
    current().send("Write-Host XL_PS_OK\r");
    add(true);
    break;
  case 1:
    current().send("echo XL_CMD_OK\r");
    break;
  case 2:
    current().send("\"C:\\Program Files\\Git\\usr\\bin\\vim.exe\" -Nu NONE -i "
                   "NONE -n -R xl.cpp\r");
    tabs[0]->send("& 'C:\\Program Files\\Git\\usr\\bin\\less.exe' -N xl.cpp\r");
    break;
  case 3:
    MoveWindow(win, 20, 20, 515, 321, TRUE);
    break;
  case 4:
    active = 0;
    MoveWindow(win, 20, 20, 1167, 712, TRUE);
    break;
  case 5:
    ShowWindow(win, SW_MAXIMIZE);
    break;
  case 6:
    ShowWindow(win, SW_RESTORE);
    break;
  case 7:
    for (int i = 0; i < 20; i++)
      MoveWindow(win, 10, 10, 455 + i * 25, 290 + i * 12, TRUE);
    break;
  case 8:
    zoom = 21;
    fonts();
    break;
  case 9:
    current().send(" ");
    tabs[1]->send("G");
    break;
  case 10:
    current().send("q");
    tabs[1]->send("\x1b:q!\r");
    break;
  case 11:
    active = 1;
    current().send("echo " + string(120, 'X') + "END\r");
    break;
  case 12:
    MoveWindow(win, 10, 10, 520, 345, TRUE);
    break;
  case 13:
    active = 0;
    zoom = 17;
    fonts();
    MoveWindow(win, 20, 20, 1120, 650, TRUE);
    tabs[0]->send("Write-Host "
                  "\"`e[38;2;17;129;241;48;2;60;20;80mRGB`e[0;38;5;208m256`e["
                  "38;5;244mGREY`e[0mOK\"\r");
    break;
  case 14:
    tabs[0]->send(
        "node -e 'if(process.stdout.hasColors() && !process.env.NO_COLOR) "
        "console.log(String.fromCharCode(27)+\"[92mNODE_COLOR\"+String."
        "fromCharCode(27)+\"[0m\")'\r");
    break;
  case 15:
    log << "Failures " << failures << endl;
    PostQuitMessage(failures);
    break;
  }
}

#endif
