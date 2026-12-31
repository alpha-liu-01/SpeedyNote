#ifndef ALPHABET_H_INCLUDED
#define ALPHABET_H_INCLUDED

#include <string>
#include <vector>

namespace tex {

class UnicodeBlock {
private:
  static std::vector<const UnicodeBlock*> _defined;

public:
  // predefined unicode-blocks
  static const UnicodeBlock BASIC_LATIN;
  static const UnicodeBlock LATIN1_SUPPLEMENT;
  static const UnicodeBlock CYRILLIC;
  static const UnicodeBlock GREEK;
  static const UnicodeBlock GREEK_EXTENDED;
  static const UnicodeBlock UNKNOWN;

  const wchar_t _start, _end;

  UnicodeBlock(wchar_t codePointStart, wchar_t codePointEnd)
      : _start(codePointStart), _end(codePointEnd) {}

  bool contains(wchar_t c) const;

  bool operator==(const UnicodeBlock& ub) const;

  bool operator<(const UnicodeBlock& ub) const;

  bool operator>(const UnicodeBlock& ub) const;

  static const UnicodeBlock& define(wchar_t codePointStart, wchar_t codePointEnd);

  static const UnicodeBlock& of(wchar_t c);
};

}  // namespace tex

#endif  // ALPHABET_H_INCLUDED
