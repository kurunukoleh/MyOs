#pragma once

#include <Arduino.h>
#include <Adafruit_SSD1306.h>

enum class Input { None, Up, Down, Left, Right, Push, Hold };
enum class Screen {
  Desktop, Files, Editor, Calculator, Settings, Games, Network, Terminal,
  Paint, Music, Clock, SystemInfo
};

constexpr int BUZZER_PIN = 12;
constexpr size_t MAX_TEXT = 4096;
extern Adafruit_SSD1306 display;
extern bool soundEnabled;
extern bool storageReady;

void startMyOS();
void runMyOS();
void openScreen(Screen screen);
void beginPage(const char* title);
void printLine(int y, const String& text);
void drawNetwork();
void networkInput(Input input);
void startNetwork();
void tickNetwork();
String requestHttps(const String& url);
String networkStatus();
String httpsStatus();

// Shared by the editor and network setup.
struct Keyboard {
  int row = 0;
  int col = 0;
  int page = 0;
  void draw() const;
  bool handle(Input input, String& text, size_t limit);
};
