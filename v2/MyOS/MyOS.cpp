#include "MyOS.h"

#include <Wire.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_timer.h>
#include <cmath>
#include <ctime>

namespace {
constexpr int JOY_X = 1;
constexpr int JOY_Y = 2;
constexpr int JOY_SW = 4;
constexpr int JOY_CENTER = 2048;
constexpr int JOY_DEADZONE = 700;
constexpr int I2C_SDA = 8;
constexpr int I2C_SCL = 9;
constexpr char TEMP_PATH[] = "/.myos-write.tmp";

Preferences settings;
bool centralEuropeanTime = true;
Screen current = Screen::Desktop;
int selectedApp = 0;
int firstApp = 0;
uint32_t lastRefresh = 0;
bool refreshDisplay = true;

struct App {
  const char* name;
  Screen screen;
  void (*draw)();
  void (*input)(Input);
  uint16_t refreshInterval = 0;
};

Keyboard editorKeys;
String editorText;
String editorPath;
String fileName;
String message;
bool namingFile = false;
bool readingFile = false;
size_t readerOffset = 0;
int fileIndex = 0;
int fileCount = 0;

void drawDesktop();
void redraw();

Input axisInput(int value, Input low, Input high) {
  if (value < JOY_CENTER - JOY_DEADZONE) return low;
  if (value > JOY_CENTER + JOY_DEADZONE) return high;
  return Input::None;
}

Input readJoystick(uint32_t now) {
  static bool raw = false, stable = false, longSent = false;
  static uint32_t changed = 0, pressedAt = 0, movedAt = 0;
  static Input lastMove = Input::None;
  const bool pressed = digitalRead(JOY_SW) == LOW;
  if (pressed != raw) {
    raw = pressed;
    changed = now;
  }
  if (raw != stable && now - changed >= 25) {
    stable = raw;
    if (stable) {
      pressedAt = now;
      longSent = false;
    } else if (!longSent) {
      return Input::Push;
    }
  }
  if (stable && !longSent && now - pressedAt >= 750) {
    longSent = true;
    return Input::Hold;
  }
  Input move = axisInput(analogRead(JOY_Y), Input::Down, Input::Up);
  if (move == Input::None) move = axisInput(analogRead(JOY_X), Input::Right, Input::Left);
  if (move != lastMove || now - movedAt >= 180) {
    lastMove = move;
    movedAt = now;
    return move;
  }
  return Input::None;
}

const char keys[][3][11] = {
  {"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ0123"},
  {"abcdefghij", "klmnopqrst", "uvwxyz4567"},
  {"89!@#$%^&*", "()_+-=[]{}", ":;,.?/\\|' "},
  {"\"<>~`01234", "56789\t\n@_", "-./:+*?=&#"}
};

String tail(const String& text, size_t width = 21) {
  String visible = text.length() > width ? text.substring(text.length() - width) : text;
  visible.replace('\n', ' ');
  visible.replace('\r', ' ');
  visible.replace('\t', ' ');
  return visible;
}

bool visibleFile(File& file) {
  return !file.isDirectory() && String(file.path()) != TEMP_PATH;
}

bool writeFile(const String& path, const String& data) {
  if (!storageReady) return false;
  File out = LittleFS.open(TEMP_PATH, FILE_WRITE);
  if (!out) return false;
  const bool written = out.write(reinterpret_cast<const uint8_t*>(data.c_str()), data.length())
                       == data.length();
  out.close();
  if (written && LittleFS.rename(TEMP_PATH, path.c_str())) return true;
  LittleFS.remove(TEMP_PATH);
  return false;
}

void drawFiles() {
  beginPage("FILES");
  if (!storageReady) {
    printLine(20, "LittleFS unavailable");
    return;
  }
  const int first = max(0, fileIndex - 3);
  fileCount = 0;
  File dir = LittleFS.open("/");
  for (File file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (!visibleFile(file)) continue;
    if (fileCount >= first && fileCount < first + 4) {
      printLine(12 + (fileCount - first) * 9,
                String(fileCount == fileIndex ? "> " : "  ") + file.name());
    }
    ++fileCount;
  }
  if (!fileCount) printLine(20, "No files yet");
  printLine(55, message.isEmpty() ? "Push open  Hold back" : message);
}

void filesInput(Input input) {
  if (input == Input::Up) fileIndex = max(0, fileIndex - 1);
  if (input == Input::Down && fileCount) fileIndex = min(fileCount - 1, fileIndex + 1);
  if (input != Input::Push || !fileCount) return;
  File dir = LittleFS.open("/");
  int index = 0;
  for (File file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (!visibleFile(file) || index++ != fileIndex) continue;
    if (file.size() > MAX_TEXT) {
      message = "File exceeds 4 KiB";
      return;
    }
    editorText = "";
    if (file.size() && !editorText.reserve(file.size())) {
      message = "Out of memory";
      return;
    }
    char buffer[128];
    size_t count;
    while ((count = file.read(reinterpret_cast<uint8_t*>(buffer), sizeof(buffer))) != 0) {
      if (memchr(buffer, '\0', count) || !editorText.concat(buffer, count)) {
        message = "Cannot edit this file";
        return;
      }
    }
    if (editorText.length() != file.size()) {
      message = "Read failed";
      return;
    }
    editorPath = file.path();
    openScreen(Screen::Editor);
    readingFile = true;
    readerOffset = 0;
    return;
  }
  message = "File unavailable";
}

size_t nextReaderLine(size_t offset) {
  int width = 0;
  while (offset < editorText.length() && width < 21) {
    const char c = editorText[offset++];
    if (c == '\n') return offset;
    if (c != '\r') ++width;
  }
  if (offset < editorText.length() && editorText[offset] == '\n') ++offset;
  return offset;
}

void drawEditor() {
  if (readingFile) {
    beginPage("READ FILE");
    size_t cursor = readerOffset;
    for (int line = 0; line < 5 && cursor < editorText.length(); ++line) {
      display.setCursor(0, 11 + line * 8);
      const size_t end = nextReaderLine(cursor);
      while (cursor < end) {
        const char c = editorText[cursor++];
        if (c != '\r' && c != '\n') display.write(c == '\t' ? ' ' : c);
      }
    }
    printLine(55, "Push edit   Hold back");
    return;
  }
  beginPage(namingFile ? "SAVE AS (.txt)" : "TEXT EDITOR");
  printLine(12, message.isEmpty() ? tail(namingFile ? fileName : editorText) : message);
  editorKeys.draw();
}

void editorInput(Input input) {
  if (readingFile) {
    if (input == Input::Hold) openScreen(Screen::Files);
    if (input == Input::Push) readingFile = false;
    if (input == Input::Up && readerOffset) {
      size_t previous = 0;
      while (nextReaderLine(previous) < readerOffset) previous = nextReaderLine(previous);
      readerOffset = previous;
    }
    if (input == Input::Down) {
      const size_t next = nextReaderLine(readerOffset);
      if (next < editorText.length()) readerOffset = next;
    }
    return;
  }
  if (input == Input::Hold && namingFile) {
    namingFile = false;
    editorKeys = {};
    return;
  }

  String& field = namingFile ? fileName : editorText;
  if (!editorKeys.handle(input, field, namingFile ? 24 : MAX_TEXT)) return;
  if (!storageReady) {
    message = "LittleFS unavailable";
    return;
  }
  if (editorPath.isEmpty() && !namingFile) {
    namingFile = true;
    fileName = "";
    editorKeys = {};
    return;
  }
  String path = editorPath;
  if (namingFile) {
    if (fileName.isEmpty()) {
      message = "Enter a file name";
      return;
    }
    for (size_t i = 0; i < fileName.length(); ++i) {
      const char c = fileName[i];
      if (!isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
        message = "Use A-Z 0-9 _ -";
        return;
      }
    }
    path = "/" + fileName + ".txt";
    if (LittleFS.exists(path.c_str())) {
      message = "File already exists";
      return;
    }
  }
  if (!writeFile(path, editorText)) {
    message = "Save failed";
    return;
  }
  editorPath = path;
  namingFile = false;
  editorKeys = {};
  message = "Saved";
}

constexpr const char* calcKeys[] = {"789/", "456*", "123-", "0.=+", "<C"};
String expression;
int calcRow = 0, calcCol = 0;
bool calcResult = false;

double parseNumber(const char*& next, bool& ok) {
  const char* digit = next + (*next == '-' || *next == '+');
  if (!isdigit(*digit) && *digit != '.') {
    ok = false;
    return 0;
  }
  char* end;
  const double value = strtod(next, &end);
  ok = end != next;
  next = end;
  return value;
}

bool evaluate(const String& equation, double& result) {
  const char* next = equation.c_str();
  bool ok = true;
  double term = parseNumber(next, ok);
  result = 0;
  while (ok && *next) {
    char op = *next++;
    const double value = parseNumber(next, ok);
    switch (op) {
      case '*': term *= value; break;
      case '/':
        if (value == 0) return false;
        term /= value;
        break;
      case '+': result += term; term = value; break;
      case '-': result += term; term = -value; break;
      default: return false;
    }
  }
  result += term;
  return ok && isfinite(result);
}

void drawCalculator() {
  beginPage("CALCULATOR");
  printLine(12, message.isEmpty() ? tail(expression) : message);
  for (int row = 0; row < 5; ++row) {
    for (int col = 0; calcKeys[row][col]; ++col) {
      display.setCursor(col * 24, 23 + row * 8);
      display.printf("%c%c%c", row == calcRow && col == calcCol ? '[' : ' ',
                     calcKeys[row][col], row == calcRow && col == calcCol ? ']' : ' ');
    }
  }
}

void calculatorInput(Input input) {
  if (input == Input::Up) calcRow = max(0, calcRow - 1);
  if (input == Input::Down) calcRow = min(4, calcRow + 1);
  const int last = strlen(calcKeys[calcRow]) - 1;
  if (input == Input::Left) --calcCol;
  if (input == Input::Right) ++calcCol;
  calcCol = constrain(calcCol, 0, last);
  if (input != Input::Push) return;
  const char key = calcKeys[calcRow][calcCol];
  if (key == '=') {
    double result;
    if (evaluate(expression, result)) {
      char buffer[24];
      snprintf(buffer, sizeof(buffer), "%.10g", result);
      expression = buffer;
      calcResult = true;
    } else {
      message = "Invalid expression";
    }
  } else if (key == '<') {
    if (expression.length()) expression.remove(expression.length() - 1);
    calcResult = false;
  } else if (key == 'C') {
    expression = "";
    calcResult = false;
  } else {
    if (calcResult && !strchr("+-*/", key)) expression = "";
    if (expression.length() < 40) expression += key;
    calcResult = false;
  }
}

int settingsRow = 0;
bool confirmFormat = false;

void applyTimeZone() {
  setenv("TZ", centralEuropeanTime ? "CET-1CEST,M3.5.0,M10.5.0/3" : "UTC0", 1);
  tzset();
}

void drawSettings() {
  beginPage("SETTINGS");
  if (confirmFormat) {
    printLine(15, "Format LittleFS?");
    printLine(28, "Push erases FS data");
    printLine(42, "Hold cancels");
    return;
  }
  printLine(13, String(settingsRow == 0 ? "> " : "  ") + "Key sound " + (soundEnabled ? "ON" : "OFF"));
  printLine(24, String(settingsRow == 1 ? "> " : "  ") + "Time zone " + (centralEuropeanTime ? "CET" : "UTC"));
  if (!storageReady) printLine(35, String(settingsRow == 2 ? "> " : "  ") + "Initialize LittleFS");
  printLine(55, message.isEmpty() ? "Push toggle Hold back" : message);
}

void settingsInput(Input input) {
  if (confirmFormat) {
    if (input == Input::Hold) confirmFormat = false;
    if (input == Input::Push) {
      storageReady = LittleFS.begin(true);
      confirmFormat = false;
      settingsRow = 0;
      message = storageReady ? "LittleFS mounted" : "LittleFS init failed";
    }
    return;
  }
  if (input == Input::Up) settingsRow = max(0, settingsRow - 1);
  if (input == Input::Down) settingsRow = min(storageReady ? 1 : 2, settingsRow + 1);
  if (input != Input::Push) return;
  if (settingsRow == 0) {
    soundEnabled = !soundEnabled;
    if (!settings.putBool("sound", soundEnabled)) message = "Settings not saved";
  } else if (settingsRow == 1) {
    centralEuropeanTime = !centralEuropeanTime;
    applyTimeZone();
    if (!settings.putBool("cet", centralEuropeanTime)) message = "Settings not saved";
  } else confirmFormat = true;
}

Keyboard terminalKeys;
String terminalLine, terminalReply;
bool terminalWaiting = false;

void executeCommand(String command) {
  terminalWaiting = false;
  command.trim();
  const int space = command.indexOf(' ');
  String verb = space < 0 ? command : command.substring(0, space);
  verb.toUpperCase();
  if (verb == "HELP") {
    terminalReply = "HELP LS MEM IP TIME GET NET CLEAR";
  } else if (verb == "LS") {
    if (!storageReady) {
      terminalReply = "LittleFS unavailable";
    } else {
      File dir = LittleFS.open("/");
      terminalReply = "";
      for (File file = dir.openNextFile(); file && terminalReply.length() < 200; file = dir.openNextFile()) {
        if (visibleFile(file)) terminalReply += String(file.name()) + " ";
      }
      if (terminalReply.isEmpty()) terminalReply = "No files";
    }
  } else if (verb == "MEM") {
    terminalReply = String(ESP.getFreeHeap()) + " bytes free";
  } else if (verb == "IP") {
    terminalReply = networkStatus();
  } else if (verb == "TIME") {
    const time_t now = time(nullptr);
    struct tm local;
    char buffer[32];
    if (now > 1700000000 && localtime_r(&now, &local)) {
      strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
      terminalReply = buffer;
    } else {
      terminalReply = "Clock awaiting NTP";
    }
  } else if (verb == "GET") {
    terminalReply = space > 0 ? requestHttps(command.substring(space + 1)) : "GET https://URL";
    terminalWaiting = terminalReply == "HTTPS running...";
  } else if (verb == "NET") {
    terminalReply = httpsStatus();
  } else if (verb == "CLEAR" || verb.isEmpty()) {
    terminalReply = "";
  } else {
    terminalReply = "Unknown. Try HELP";
  }
  if (!terminalReply.isEmpty()) Serial.println(terminalReply);
}

void drawTerminal() {
  beginPage("TERMINAL");
  if (terminalWaiting) terminalReply = httpsStatus();
  printLine(12, terminalLine.isEmpty() ? terminalReply : "> " + tail(terminalLine, 19));
  terminalKeys.draw();
}

void terminalInput(Input input) {
  if (terminalKeys.handle(input, terminalLine, 192)) {
    executeCommand(terminalLine);
    terminalLine = "";
    terminalKeys = {};
  }
}

int gameX = 0, gameY = 0, targetX = 7, targetY = 3, score = 0;
uint32_t gameStarted = 0;

void moveCursor(Input input, int& x, int& y, int width, int height) {
  x += (input == Input::Right) - (input == Input::Left);
  y += (input == Input::Down) - (input == Input::Up);
  x = constrain(x, 0, width - 1);
  y = constrain(y, 0, height - 1);
}

void drawGames() {
  beginPage("CATCH THE DOT");
  if (!gameStarted || millis() - gameStarted >= 30000) {
    printLine(18, "Score " + String(score));
    printLine(32, "Push to play (30s)");
    printLine(55, "Hold back");
    return;
  }
  display.drawRect(0, 12, 122, 39, SSD1306_WHITE);
  display.drawCircle(6 + targetX * 11, 17 + targetY * 7, 2, SSD1306_WHITE);
  display.fillRect(4 + gameX * 11, 15 + gameY * 7, 5, 5, SSD1306_WHITE);
  printLine(55, "Score " + String(score) + " Time " + String(30 - (millis() - gameStarted) / 1000));
}

void gamesInput(Input input) {
  if (!gameStarted || millis() - gameStarted >= 30000) {
    if (input == Input::Push) {
      gameStarted = millis();
      gameX = gameY = score = 0;
      targetX = 7;
      targetY = 3;
    }
    return;
  }
  moveCursor(input, gameX, gameY, 11, 5);
  if (gameX == targetX && gameY == targetY) {
    ++score;
    const int target = (gameY * 11 + gameX + random(1, 55)) % 55;
    targetX = target % 11;
    targetY = target / 11;
  }
}

int paintX = 0, paintY = 0;
uint32_t canvas[14] = {};

void drawPaint() {
  beginPage("PAINT");
  for (int y = 0; y < 14; ++y) {
    for (int x = 0; x < 32; ++x) {
      if (canvas[y] & (1UL << x)) display.fillRect(x * 4, 11 + y * 3, 4, 3, SSD1306_WHITE);
    }
  }
  display.drawRect(paintX * 4, 11 + paintY * 3, 4, 3, SSD1306_INVERSE);
  printLine(55, "Push draw  Hold back");
}

void paintInput(Input input) {
  moveCursor(input, paintX, paintY, 32, 14);
  if (input == Input::Push) canvas[paintY] ^= 1UL << paintX;
}

constexpr int melodies[][8] = {
  {262, 294, 330, 349, 392, 440, 494, 523},
  {392, 392, 440, 392, 523, 494, 440, 392}
};
int melody = 0, note = -1;
uint32_t nextNote = 0;

void drawMusic() {
  beginPage("MUSIC");
  printLine(18, melody == 0 ? "Scale" : "Chime");
  printLine(30, note < 0 ? "Push play" : "Push stop");
  printLine(55, "Left/right track");
}

void stopMusic() {
  if (note >= 0) noTone(BUZZER_PIN);
  note = -1;
}

void musicInput(Input input) {
  if (input == Input::Left || input == Input::Right) {
    stopMusic();
    melody = 1 - melody;
  }
  if (input == Input::Push) {
    if (note >= 0) stopMusic();
    else {
      note = 0;
      nextNote = millis();
    }
  }
}

void tickMusic(uint32_t now) {
  if (note < 0 || static_cast<int32_t>(now - nextNote) < 0) return;
  if (note >= 8) {
    stopMusic();
    refreshDisplay = true;
    return;
  }
  tone(BUZZER_PIN, melodies[melody][note++], 175);
  nextNote = now + 225;
}

void drawClock() {
  beginPage("CLOCK");
  const time_t now = time(nullptr);
  struct tm local;
  char buffer[26];
  if (now > 1700000000 && localtime_r(&now, &local)) {
    strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
    display.setTextSize(2);
    printLine(16, buffer);
    display.setTextSize(1);
    strftime(buffer, sizeof(buffer), "%Y-%m-%d %Z", &local);
    printLine(39, buffer);
  } else {
    printLine(20, "Waiting for NTP");
    printLine(37, "Connect in Network");
  }
  printLine(55, "Hold back");
}

void drawSystemInfo() {
  beginPage("SYSTEM INFO");
  printLine(12, String(ESP.getChipModel()) + " " + ESP.getCpuFreqMHz() + " MHz");
  printLine(21, "Heap free " + String(ESP.getFreeHeap() / 1024) + " KiB");
  printLine(30, "Flash " + String(ESP.getFlashChipSize() / 1048576) + " MiB");
  printLine(39, storageReady ? "FS " + String(LittleFS.usedBytes() / 1024) + "/" +
                           String(LittleFS.totalBytes() / 1024) + " KiB" : "LittleFS unavailable");
  printLine(54, "Uptime " + String(esp_timer_get_time() / 1000000ULL) + " s");
}

constexpr App apps[] = {
  {"Files", Screen::Files, drawFiles, filesInput},
  {"Text editor", Screen::Editor, drawEditor, editorInput},
  {"Calculator", Screen::Calculator, drawCalculator, calculatorInput},
  {"Settings", Screen::Settings, drawSettings, settingsInput},
  {"Games", Screen::Games, drawGames, gamesInput, 250},
  {"Network", Screen::Network, drawNetwork, networkInput, 750},
  {"Terminal", Screen::Terminal, drawTerminal, terminalInput, 750},
  {"Paint", Screen::Paint, drawPaint, paintInput},
  {"Music", Screen::Music, drawMusic, musicInput},
  {"Clock", Screen::Clock, drawClock, nullptr, 1000},
  {"System Info", Screen::SystemInfo, drawSystemInfo, nullptr, 1000}
};
constexpr int appCount = sizeof(apps) / sizeof(apps[0]);

const App& activeApp() {
  return apps[static_cast<int>(current) - 1];
}

void drawDesktop() {
  beginPage("MY OS");
  for (int i = firstApp; i < firstApp + 5 && i < appCount; ++i) {
    printLine(12 + (i - firstApp) * 8, String(i == selectedApp ? "> " : "  ") + apps[i].name);
  }
  display.drawFastHLine(0, 52, 128, SSD1306_WHITE);
  printLine(56, "Joy move  Push open");
}

void desktopInput(Input input) {
  if (input == Input::Up) selectedApp = max(0, selectedApp - 1);
  if (input == Input::Down) selectedApp = min(appCount - 1, selectedApp + 1);
  if (selectedApp < firstApp) firstApp = selectedApp;
  if (selectedApp >= firstApp + 5) firstApp = selectedApp - 4;
  if (input != Input::Push) return;
  if (apps[selectedApp].screen == Screen::Editor) {
    editorText = "";
    editorPath = "";
  }
  if (apps[selectedApp].screen == Screen::Files) fileIndex = 0;
  openScreen(apps[selectedApp].screen);
}

void redraw() {
  if (current == Screen::Desktop) drawDesktop();
  else activeApp().draw();
  display.display();
}
}  // namespace

Adafruit_SSD1306 display(128, 64, &Wire, -1);
bool soundEnabled = true;
bool storageReady = false;

void Keyboard::draw() const {
  for (int y = 0; y < 3; ++y) {
    for (int x = 0; x < 10; ++x) {
      const bool selected = row == y && col == x;
      const char key = keys[page][y][x];
      display.setCursor(x * 12 + 2, 24 + y * 9);
      display.setTextColor(selected ? SSD1306_BLACK : SSD1306_WHITE,
                           selected ? SSD1306_WHITE : SSD1306_BLACK);
      display.write(key == '\n' ? 'N' : (key == '\t' ? '_' : key));
    }
  }
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 55);
  display.printf("%s %s %s", row == 3 && col == 0 ? "[DEL]" : " DEL ",
                 row == 3 && col == 1 ? "[PAGE]" : " PAGE ",
                 row == 3 && col == 2 ? "[OK]" : " OK ");
}

bool Keyboard::handle(Input input, String& field, size_t limit) {
  if (input == Input::Up) --row;
  if (input == Input::Down) ++row;
  if (input == Input::Left) --col;
  if (input == Input::Right) ++col;
  row = constrain(row, 0, 3);
  col = constrain(col, 0, row == 3 ? 2 : 9);
  if (input != Input::Push) return false;
  if (row < 3) {
    if (field.length() < limit) {
      const char key = keys[page][row][col];
      field += key == '\t' ? ' ' : key;
    }
  } else if (col == 0 && field.length()) {
    field.remove(field.length() - 1);
  } else if (col == 1) {
    page = (page + 1) % (sizeof(keys) / sizeof(keys[0]));
  }
  return row == 3 && col == 2;
}

void beginPage(const char* title) {
  display.clearDisplay();
  display.setTextWrap(false);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  printLine(0, title);
  display.drawFastHLine(0, 9, 128, SSD1306_WHITE);
}

void printLine(int y, const String& text) {
  display.setCursor(0, y);
  display.print(text);
}

void openScreen(Screen screen) {
  if (current == Screen::Music) stopMusic();
  current = screen;
  message = "";
  if (screen == Screen::Editor) {
    editorKeys = {};
    namingFile = false;
    readingFile = false;
  }
  refreshDisplay = true;
}

void startMyOS() {
  Serial.begin(115200);
  pinMode(JOY_SW, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  if (settings.begin("myos", false)) {
    soundEnabled = settings.getBool("sound", true);
    centralEuropeanTime = settings.getBool("cet", true);
  }
  applyTimeZone();
  storageReady = LittleFS.begin(false);
  if (storageReady && LittleFS.exists(TEMP_PATH)) LittleFS.remove(TEMP_PATH);
  Wire.begin(I2C_SDA, I2C_SCL);
  const bool oledReady = display.begin(SSD1306_SWITCHCAPVCC, 0x3C, true, false);
  if (!oledReady) Serial.println("OLED init failed");
  startNetwork();
  // Keep the Serial console and network usable if display allocation fails.
  if (!display.getBuffer()) refreshDisplay = false;
}

void runMyOS() {
  static String serialLine;
  static bool serialOverflow = false;
  for (int i = 0; i < 32 && Serial.available(); ++i) {
    const char c = Serial.read();
    if (c == '\n') {
      if (serialOverflow) Serial.println("Command too long");
      else if (serialLine.length()) executeCommand(serialLine);
      serialLine = "";
      serialOverflow = false;
      if (current == Screen::Terminal) refreshDisplay = true;
    } else if (c != '\r') {
      if (serialLine.length() < 192) serialLine += c;
      else serialOverflow = true;
    }
  }
  tickNetwork();
  const uint32_t now = millis();
  tickMusic(now);
  const Input input = readJoystick(now);
  if (input != Input::None) {
    message = "";
    if (soundEnabled && current != Screen::Music) tone(BUZZER_PIN, 2000, 30);
    if (current == Screen::Desktop) desktopInput(input);
    else if (input == Input::Hold && !(current == Screen::Editor && (namingFile || readingFile))
             && !(current == Screen::Settings && confirmFormat) && current != Screen::Network) {
      openScreen(Screen::Desktop);
    }
    else if (activeApp().input) activeApp().input(input);
    refreshDisplay = true;
  }
  const uint16_t refreshEvery = current == Screen::Desktop ? 0 : activeApp().refreshInterval;
  if (display.getBuffer() && (refreshDisplay || (refreshEvery && now - lastRefresh >= refreshEvery))) {
    redraw();
    lastRefresh = now;
    refreshDisplay = false;
  }
  delay(8);
}
