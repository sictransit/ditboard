#pragma once

#include <stdint.h>

// Include after the keyboard key constants have been defined.
enum CommandAction {
  COMMAND_KEY,
  COMMAND_CTRL_MODE,
  COMMAND_HELP,
  COMMAND_FASTER,
  COMMAND_SLOWER,
  COMMAND_TONE,
  COMMAND_GAME_MODE,
  COMMAND_PRACTICE
};

struct Command {
  char selector;
  uint8_t key;
  const char* label;
  const char* help;
  CommandAction action;
};

const Command COMMANDS[] = {
  {'U', KEY_UP_ARROW, "<UP>", "Up", COMMAND_KEY},
  {'D', KEY_DOWN_ARROW, "<DOWN>", "Down", COMMAND_KEY},
  {'L', KEY_LEFT_ARROW, "<LEFT>", "Left", COMMAND_KEY},
  {'R', KEY_RIGHT_ARROW, "<RIGHT>", "Right", COMMAND_KEY},
  {'H', KEY_HOME, "<HOME>", "Home", COMMAND_KEY},
  {'E', KEY_END, "<END>", "End", COMMAND_KEY},
  {'X', KEY_DELETE, "<DEL>", "Delete", COMMAND_KEY},
  {'T', KEY_TAB, "<TAB>", "Tab", COMMAND_KEY},
  {'N', KEY_RETURN, "<ENTER>", "Enter", COMMAND_KEY},
  {'C', 0, "<CTRL MODE>", "Toggle CTRL mode", COMMAND_CTRL_MODE},
  {'Q', 0, "<FASTER>", "Paddle +5 WPM", COMMAND_FASTER},
  {'S', 0, "<SLOWER>", "Paddle -5 WPM", COMMAND_SLOWER},
  {'F', 0, "<TONE>", "Sidetone: F resets to 1175 Hz; F2-F30 sets 200-3000 Hz", COMMAND_TONE},
  {'G', 0, "<GAME MODE>", "Toggle gaming mode", COMMAND_GAME_MODE},
  {'P', 0, "<PRACTICE>", "Callsign practice (offline)", COMMAND_PRACTICE},
  {'?', 0, "<HELP>", "Help", COMMAND_HELP},
};
