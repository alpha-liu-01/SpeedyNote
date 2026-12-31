#ifndef BUDGET_H_INCLUDED
#define BUDGET_H_INCLUDED

// SpeedyNote: a formula may come from somebody else. It gets so many steps and may be so deep,
// then it is given up like one that can't be read.

#include "utils/exceptions.h"

namespace tex {

class Budget {
private:
  inline static long _steps = 0;
  inline static int _depth = 0;
  inline static int _popped = 0;

public:
  static const int MAX_DEPTH = 60;    // of formulas within formulas
  static const int MAX_POPPED = 200;  // atoms that became part of the next one, as with x'''
  static const int MAX_COLS = 100;

  static void start(long steps) {
    _steps = steps;
    _depth = _popped = 0;
  }

  static void step(long n = 1) {
    if (n < 0 || (_steps -= n) < 0) throw ex_parse("Too long!");
  }

  static void pop() {
    if (++_popped > MAX_POPPED) throw ex_parse("Too deep!");
  }

  class Deeper {
  public:
    Deeper() {
      if (_depth >= MAX_DEPTH) throw ex_parse("Too deep!");
      ++_depth;
    }

    ~Deeper() { --_depth; }
  };
};

}  // namespace tex

#endif  // BUDGET_H_INCLUDED
