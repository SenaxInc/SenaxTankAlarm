// Host check of two pairs of field lists in the server sketch that are kept by hand
//
// The server saves the sensor registry and the client metadata on a schedule, and the save
// may wait when only readings changed (TankAlarm_FlashSave.h, SaveGate). Two functions of the
// sketch decide what may not wait: sensorRegistryKeyHash() and clientMetadataKeyHash(). A
// change of a field they read is saved at the next 5-minute save. Two others decide what is
// saved at all: saveSensorRegistry() and saveClientMetadataCache(). The hash and the save
// function of a file each name their fields, in two places of the sketch.
//
// A field that is added to a save function and not to its hash waits like a reading when it
// changes: the registry's up to an hour, the metadata's up to six. A restart in that time
// takes the change back, and nothing says so. For a level that the next report brings again
// that is the intent. For a name, a setting or an alarm state it is a fault.
//
// This test reads the sketch's text and holds the two lists against each other:
//  - a field that a save function writes is read by the file's hash, or it is named below as
//    a reading;
//  - a hash reads no field that is not saved (it would ask for saves that change nothing);
//  - no field is named below as a reading and read by the hash as well;
//  - the two fields that a hash reads only as "known or not" (a client's supply voltage and
//    its signal bars) are read that way and no other.
// So whoever adds a saved field has to say which of the two it is. The test cannot tell
// whether that was said rightly: what a restart may take back is for a person to decide.
//
// How the four functions are read. Each is taken apart into its tokens (names, numbers,
// literals, signs), so blanks and line breaks mean nothing, a field named in a comment or
// inside a literal is not a field that is used, and '\0' is not 'X'. Then the test reads the
// one loop over the records in each function, statement by statement, and it knows only
// these statements:
//  - first `const <Record> &rec = <records>[i];`, then the line that leaves out a record
//    that is not saved, the same line in both functions;
//  - in a hash: `h.text(rec.field);`, `h.number(rec.field);`, `h.flag(rec.field);` and the
//    forms named below as known or not. Only these make a field one that the hash reads;
//  - in a save function: `JsonObject obj = arr.add<JsonObject>();`, then `obj["key"] = <value>;`
//    and `if (<condition>)`, with or without `else`, around such writes. A field is saved
//    when a write's value names it. A field that only a condition names is saved when the
//    condition is that field alone, `if (rec.field)`, and decides a write: a flag.
// Of a flag only "set or not" reaches the hash or the file, so `h.flag(rec.field);` and a
// condition alone count only for a field that the record's struct declares as a `bool`.
// Anything else in such a loop fails the test, and so does the record's name, the records'
// array or the loop's index in any other place: the test may not pass because it sees less
// than is there. Whoever gives a function another shape teaches the test that shape. The
// test's own cases, at the end of this file, hold the reading itself to that: a small model
// of the two functions, and changes to it that have to fail, or to pass.
//
// What it does not see: a function that the four call, a macro, another function that writes
// the same file, a second definition of one of the four that the preprocessor chooses, and
// what a save function does outside its loop, preprocessor lines there included (there it
// only may not name the record or the records' array). It does not read the loaders either:
// whether a restart reads back what was saved is not its question.
//
// The sketch is read as text because the four functions are part of it: they cannot be
// compiled without the rest. `make test` passes the sketch's path (SERVER_SKETCH). A path
// given as the program's first argument is read instead.

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#ifndef SERVER_SKETCH
#error "SERVER_SKETCH is not defined: build this test with the suite's Makefile"
#endif

static long gChecks = 0;
static long gFailures = 0;

// While the test runs one of its own cases, what the reading finds is collected here and is
// neither counted nor printed: the case says whether a failure was due.
struct Collected {
  long failures = 0;
  std::string said;
};
static Collected *gCollect = nullptr;

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
static void check(bool ok, const char *format, ...) {
  if (gCollect == nullptr) ++gChecks;
  if (ok) return;
  va_list args;
  va_start(args, format);
  va_list again;
  va_copy(again, args);
  const int length = vsnprintf(nullptr, 0, format, args);
  va_end(args);
  std::string text(length > 0 ? static_cast<size_t>(length) : 0, '\0');
  if (length > 0) vsnprintf(&text[0], text.size() + 1, format, again);
  va_end(again);
  if (gCollect != nullptr) {
    ++gCollect->failures;
    gCollect->said += text;
    gCollect->said += '\n';
    return;
  }
  ++gFailures;
  fprintf(stderr, "FAILED: %s\n", text.c_str());
}

// ---------------------------------------------------------------------------------------
// The lists this test knows. The fields a hash reads are taken from the sketch.
// ---------------------------------------------------------------------------------------

// Readings of a sensor: what its client's next report brings again. A change of these alone
// may wait (FLASH_REGISTRY_READINGS_SAVE_MS).
static const char *const kRegistryReadings[] = {
  "currentValue",        // the level
  "sensorMa",            // what it was measured from
  "sensorVoltage",
  "lastUpdateEpoch",     // the time of the last report. One that ends a long silence does not
                         // wait all the same: sensorRegistryBehind() looks at this field.
  "previousValue",       // the earlier level and its time, for the 24-hour comparison
  "previousLevelEpoch",
  "readingEpoch",        // pull request 332's: when the level was measured. Every report
                         // brings it, with the level it belongs to. Not saved before 332.
};

// Readings of a client (FLASH_METADATA_READINGS_SAVE_MS)
static const char *const kMetadataReadings[] = {
  "vinVoltageEpoch",     // the time of the supply voltage
  "signalRssi",          // the signal's values and their time
  "signalRsrp",
  "signalRsrq",
  "signalRat",
  "signalEpoch",
  "locationEpoch",       // since when the client is where it is (the place itself is in the hash)
  "nwsGridValid",        // the weather grid of the place: a cache that is looked up again
  "nwsGridOffice",
  "nwsGridX",
  "nwsGridY",
};

// What a hash reads only as "known or not". The value is a reading, but whether there is one
// at all must be right after a restart. Each is given as the hash has to read it: its tokens
// in one line, as joined() below writes them.
struct KnownOrNot {
  const char *field;
  const char *readAs;
};
static const KnownOrNot kMetadataKnownOrNot[] = {
  {"vinVoltage", "h.flag(meta.vinVoltage>0.0f);"},
  {"signalBars", "h.flag(meta.signalBars>=0);"},
};

// What every hash and every save function has around the statements that name fields, in the
// same form
static const char kHashBegins[] = "{flashsave::Hash h;";               // then the loop
static const char kHashEnds[] = "return h.value;}";                    // right after the loop
static const char kSaveEntry[] = "JsonObject obj=arr.add<JsonObject>();";  // a record's entry

// ---------------------------------------------------------------------------------------
// Reading the sketch: a function's tokens
// ---------------------------------------------------------------------------------------

static bool readFile(const char *path, std::string &text) {
  text.clear();
  FILE *f = fopen(path, "rb");
  if (f == nullptr) return false;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  const bool ok = ferror(f) == 0;
  fclose(f);
  return ok;
}

static bool isNameChar(char c) {
  return isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

static bool isBlank(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

// Where the definitions of `name` begin: the lines that start with "static " and end with
// " <name>() {". The index of that last brace, for each.
static std::vector<size_t> definitionsOf(const std::string &sketch, const char *name) {
  std::vector<size_t> found;
  const std::string tail = std::string(" ") + name + "() {";
  size_t lineStart = 0;
  while (lineStart < sketch.size()) {
    size_t lineEnd = sketch.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = sketch.size();
    size_t end = lineEnd;
    while (end > lineStart && (sketch[end - 1] == '\r' || sketch[end - 1] == ' ' || sketch[end - 1] == '\t')) --end;
    const size_t length = end - lineStart;
    if (length >= 7 + tail.size() && sketch.compare(lineStart, 7, "static ") == 0 &&
        sketch.compare(end - tail.size(), tail.size(), tail) == 0) {
      found.push_back(end - 1);
    }
    lineStart = lineEnd + 1;
  }
  return found;
}

struct Token {
  enum Kind { NAME, NUMBER, STRING, CHARACTER, SIGN, DIRECTIVE };
  Kind kind = SIGN;
  std::string text;
  size_t at = 0;  // where it begins in the sketch
  int line = 0;   // of the sketch, counted from 1
};

static bool isName(const Token &token, const std::string &text) {
  return token.kind == Token::NAME && token.text == text;
}

static bool isSign(const Token &token, const char *text) {
  return token.kind == Token::SIGN && token.text == text;
}

// The tokens of the function whose opening brace is at `open`, from that brace to the one
// that closes it. Comments are left out. A string or a character literal is one token with
// its contents, and so is a preprocessor line. False, with the reason, for what this test
// does not read, because a compiler reads it another way than this function would: a line
// that goes on in the next one (the two are joined before a comment's end is looked for, so
// a comment could take a statement with it, or end early), a carriage return without a line
// feed (it ends the line, and a comment with it), a NUL character, a raw string (it may hold
// a quote), a digraph, and a backslash, a `$` or a character that is not ASCII outside of
// comments and literals (it may be part of a name). And a literal or a comment that does
// not end.
static bool tokensOfBody(const std::string &sketch, size_t open, std::vector<Token> &tokens, std::string &why) {
  static const char *const kTwoCharSigns[] = {"->", "::", "==", "!=", "<=", ">=", "&&", "||", "++", "--",
                                              "+=", "-=", "*=", "/=", "%=", "|=", "&=", "^=", "<<", ">>"};
  static const char *const kDigraphs[] = {"<%", "%>", "<:", ":>", "%:"};
  static const char *const kRawStrings[] = {"R", "LR", "uR", "UR", "u8R"};
  tokens.clear();
  const size_t size = sketch.size();
  int line = 1;
  for (size_t i = 0; i < open && i < size; ++i) {
    if (sketch[i] == '\n') ++line;
  }
  const auto fail = [&why, &line](const char *what) {
    why = std::string(what) + " (line " + std::to_string(line) + ")";
    return false;
  };
  // The end of the line that `from` is in, and where its last character other than a blank is
  const auto lineEnds = [&sketch, size](size_t from, size_t &last) {
    size_t end = sketch.find('\n', from);
    if (end == std::string::npos) end = size;
    last = end;
    while (last > from && isBlank(sketch[last - 1])) --last;
    return end;
  };
  // What a comment or a preprocessor line between `from` and `to` may not hold, or nullptr.
  // A carriage return without a line feed ends the line for the compiler, so that what
  // follows it is code again. A NUL after a backslash still lets the line go on in the next.
  static const char kReturnAlone[] = "a carriage return without a line feed after it";
  static const char kNul[] = "a NUL character";
  const auto notRead = [&sketch, size](size_t from, size_t to) -> const char * {
    for (size_t k = from; k < to; ++k) {
      if (sketch[k] == '\0') return kNul;
      if (sketch[k] == '\r' && (k + 1 >= size || sketch[k + 1] != '\n')) return kReturnAlone;
    }
    return nullptr;
  };
  int depth = 0;
  bool lineBegins = false;  // only blanks and comments on this line so far
  size_t i = open;
  while (i < size) {
    const char c = sketch[i];
    const char next = (i + 1 < size) ? sketch[i + 1] : '\0';
    if (c == '\n') {
      ++line;
      ++i;
      lineBegins = true;
      continue;
    }
    if (c == '\r' && next != '\n') return fail(kReturnAlone);
    if (isBlank(c)) {
      ++i;
      continue;
    }
    if (c == '\\') {
      size_t last;
      const size_t end = lineEnds(i, last);
      if (last == i + 1 || end == i + 1) return fail("a line that goes on in the next one, with a backslash at its end");
    }
    if (c == '/' && next == '/') {
      size_t last;
      const size_t end = lineEnds(i, last);
      if (sketch[last - 1] == '\\') return fail("a comment that goes on in the next line, with a backslash at its end");
      if (notRead(i, end) != nullptr) return fail(notRead(i, end));
      i = end;
      continue;
    }
    if (c == '/' && next == '*') {
      const size_t end = sketch.find("*/", i + 2);
      if (end == std::string::npos) return fail("a comment that does not end");
      // The compiler joins the lines first: `*\` and `/` on the next line end the comment.
      // A carriage return alone ends a line for it as well, so that one may not stand here
      // either, and with a NUL between the two the line still goes on.
      for (size_t k = i; k < end; ++k) {
        if (sketch[k] == '\n') ++line;
        if (notRead(k, k + 1) != nullptr) return fail(notRead(k, k + 1));
        if (sketch[k] != '\\') continue;
        size_t last;
        lineEnds(k, last);
        if (last == k + 1) return fail("a comment with a backslash at the end of a line");
      }
      i = end + 2;
      continue;
    }

    Token token;
    token.at = i;
    token.line = line;
    if (c == '#' && lineBegins) {
      size_t last;
      const size_t end = lineEnds(i, last);
      token.kind = Token::DIRECTIVE;
      token.text = sketch.substr(i, last - i);
      const size_t comment = token.text.rfind("/*");
      const bool commentGoesOn = comment != std::string::npos && token.text.find("*/", comment + 2) == std::string::npos;
      if (token.text.back() == '\\' || commentGoesOn) return fail("a preprocessor line that goes on in the next one");
      if (notRead(i, end) != nullptr) return fail(notRead(i, end));
      tokens.push_back(token);
      i = end;
      continue;
    }
    lineBegins = false;
    if (c == '"' || c == '\'') {
      size_t j = i + 1;
      for (;; ++j) {
        if (j < size && sketch[j] == '\\') ++j;  // the character after a backslash ends nothing
        else if (j < size && sketch[j] == c) break;
        if (j >= size || sketch[j] == '\n' || sketch[j] == '\r' || sketch[j] == '\0') {
          return fail("a string or a character literal that does not end on its line, or holds a NUL character");
        }
      }
      token.kind = (c == '"') ? Token::STRING : Token::CHARACTER;
      token.text = sketch.substr(i, j + 1 - i);
      tokens.push_back(token);
      i = j + 1;
      continue;
    }
    if (isdigit(static_cast<unsigned char>(c)) != 0 || (c == '.' && isdigit(static_cast<unsigned char>(next)) != 0)) {
      // A number as the preprocessor reads one: with its suffix, an exponent's sign and the
      // ' between digits, which is then not the beginning of a character literal
      size_t j = i + 1;
      while (j < size) {
        const char d = sketch[j];
        const bool exponentSign = (d == '+' || d == '-') && strchr("eEpP", sketch[j - 1]) != nullptr;
        const bool separator = d == '\'' && j + 1 < size && isNameChar(sketch[j + 1]);
        if (!isNameChar(d) && d != '.' && !exponentSign && !separator) break;
        ++j;
      }
      token.kind = Token::NUMBER;
      token.text = sketch.substr(i, j - i);
      tokens.push_back(token);
      i = j;
      continue;
    }
    if (isNameChar(c)) {
      size_t j = i + 1;
      while (j < size && isNameChar(sketch[j])) ++j;
      token.kind = Token::NAME;
      token.text = sketch.substr(i, j - i);
      if (j < size && sketch[j] == '"') {
        for (const char *prefix : kRawStrings) {
          if (token.text == prefix) return fail("a raw string");
        }
      }
      tokens.push_back(token);
      i = j;
      continue;
    }
    for (const char *digraph : kDigraphs) {
      if (sketch.compare(i, 2, digraph) == 0) return fail("a digraph");
    }
    // What a compiler may take for a part of a name, and this test would not: with one of
    // these, rec.label could be another field than the one that is read here
    if (c == '\\' || c == '$' || c == '@' || c == '`' || static_cast<unsigned char>(c) >= 0x7f ||
        static_cast<unsigned char>(c) < 0x20) {
      return fail("a character outside of comments and literals that this test does not read");
    }
    token.kind = Token::SIGN;
    token.text = std::string(1, c);
    for (const char *sign : kTwoCharSigns) {
      if (sketch.compare(i, 2, sign) == 0) token.text = sign;
    }
    tokens.push_back(token);
    i += token.text.size();
    if (token.text == "{") {
      ++depth;
    } else if (token.text == "}") {
      if (--depth == 0) return true;
    }
  }
  return fail("no brace that closes it");
}

// The tokens from `begin` to `end` in one line, with a blank only where two of them would
// read as one without it: `const SensorRecord&rec=gSensorRecords[i];`. Two rows of tokens
// that differ give two texts that differ, so the statements this test knows are compared in
// this form.
static std::string joined(const std::vector<Token> &t, size_t begin, size_t end) {
  static const char kSignsThatJoin[] = "+-*/%<>=!&|^~?:.";
  std::string out;
  for (size_t i = begin; i < end && i < t.size(); ++i) {
    const std::string &text = t[i].text;
    if (text.empty()) continue;
    if (!out.empty()) {
      const char a = out.back();
      const char b = text[0];
      const bool twoSigns = strchr(kSignsThatJoin, a) != nullptr && strchr(kSignsThatJoin, b) != nullptr;
      if ((isNameChar(a) && isNameChar(b)) || twoSigns) out += ' ';
    }
    out += text;
  }
  return out;
}

// The line of the sketch that a token is in, without the blanks around it
static std::string lineOf(const std::string &sketch, const Token &token) {
  size_t begin = sketch.rfind('\n', token.at);
  begin = (begin == std::string::npos) ? 0 : begin + 1;
  size_t end = sketch.find('\n', token.at);
  if (end == std::string::npos) end = sketch.size();
  while (begin < end && isBlank(sketch[begin])) ++begin;
  while (end > begin && isBlank(sketch[end - 1])) --end;
  return sketch.substr(begin, end - begin);
}

// The index of the bracket that closes the one at `open`, or `end` when there is none
// before `end`
static size_t closing(const std::vector<Token> &t, size_t open, size_t end) {
  const std::string opens = t[open].text;
  const char *closes = (opens == "(") ? ")" : (opens == "[") ? "]" : "}";
  int depth = 0;
  for (size_t i = open; i < end; ++i) {
    if (t[i].kind != Token::SIGN) continue;
    if (t[i].text == opens) {
      ++depth;
    } else if (t[i].text == closes) {
      if (--depth == 0) return i;
    }
  }
  return end;
}

// ---------------------------------------------------------------------------------------
// Reading the sketch: a loop's statements
// ---------------------------------------------------------------------------------------

struct Statement {
  enum Kind { SIMPLE, IF, BLOCK };
  Kind kind = SIMPLE;
  size_t begin = 0;      // its tokens: from begin to end, end not included
  size_t end = 0;
  size_t condBegin = 0;  // IF: the tokens of its condition, without the parentheses
  size_t condEnd = 0;
  std::vector<Statement> then;    // IF: the statement it decides. BLOCK: its statements
  std::vector<Statement> orElse;  // IF: the statement after `else`, when there is one
};

static bool readStatements(const std::vector<Token> &t, size_t begin, size_t end, std::vector<Statement> &out,
                           std::string &why);

// Reads the statement that begins at `at`, in tokens that end at `end`. Three kinds are
// told apart: a block, an `if` with what it decides, and a statement that ends with its `;`.
// False, with the reason, for a loop, a switch, a jump to a label, a preprocessor line and
// whatever does not end.
static bool readStatement(const std::vector<Token> &t, size_t at, size_t end, Statement &out, std::string &why) {
  static const char *const kNotRead[] = {"for", "while", "do", "switch", "try", "else", "case", "default", "goto"};
  out = Statement();
  out.begin = at;
  const auto fail = [&](const char *what) {
    const size_t shown = (end - at > 12) ? at + 12 : end;  // its first tokens
    why = std::string(what) + " in line " + std::to_string(t[at].line) + ": `" + joined(t, at, shown) + "`";
    return false;
  };
  if (t[at].kind == Token::DIRECTIVE) return fail("a preprocessor line");
  if (isSign(t[at], "{")) {
    const size_t close = closing(t, at, end);
    if (close == end) return fail("a block that does not end");
    out.kind = Statement::BLOCK;
    out.end = close + 1;
    return readStatements(t, at + 1, close, out.then, why);
  }
  if (isName(t[at], "if")) {
    if (at + 1 >= end || !isSign(t[at + 1], "(")) return fail("an `if` without a condition in parentheses");
    const size_t close = closing(t, at + 1, end);
    if (close == end || close + 1 >= end) return fail("an `if` that does not end");
    out.kind = Statement::IF;
    out.condBegin = at + 2;
    out.condEnd = close;
    Statement then;
    if (!readStatement(t, close + 1, end, then, why)) return false;
    out.end = then.end;
    out.then.push_back(then);
    if (out.end < end && isName(t[out.end], "else")) {
      if (out.end + 1 >= end) return fail("an `else` with nothing after it");
      Statement orElse;
      if (!readStatement(t, out.end + 1, end, orElse, why)) return false;
      out.end = orElse.end;
      out.orElse.push_back(orElse);
    }
    return true;
  }
  for (const char *word : kNotRead) {
    if (isName(t[at], word)) return fail("a loop, a switch or a jump");
  }
  int round = 0, square = 0, curly = 0;
  for (size_t i = at; i < end; ++i) {
    if (t[i].kind == Token::DIRECTIVE) return fail("a preprocessor line inside a statement");
    if (t[i].kind != Token::SIGN) continue;
    const std::string &sign = t[i].text;
    if (sign == "(") ++round;
    else if (sign == ")") --round;
    else if (sign == "[") ++square;
    else if (sign == "]") --square;
    else if (sign == "{") ++curly;
    else if (sign == "}") --curly;
    else if (sign == ";" && round == 0 && square == 0 && curly == 0) {
      out.end = i + 1;
      return true;
    }
  }
  return fail("a statement without its `;`");
}

static bool readStatements(const std::vector<Token> &t, size_t begin, size_t end, std::vector<Statement> &out,
                           std::string &why) {
  out.clear();
  size_t at = begin;
  while (at < end) {
    Statement statement;
    if (!readStatement(t, at, end, statement, why)) return false;
    out.push_back(statement);
    at = statement.end;
  }
  return true;
}

// The fields of `var` that the tokens from `begin` to `end` name, as var.field
static std::set<std::string> fieldsIn(const std::vector<Token> &t, size_t begin, size_t end, const std::string &var) {
  std::set<std::string> fields;
  for (size_t i = begin; i + 2 < end; ++i) {
    if (isName(t[i], var) && isSign(t[i + 1], ".") && t[i + 2].kind == Token::NAME) fields.insert(t[i + 2].text);
  }
  return fields;
}

// Where the tokens from `begin` to `end` name `var` other than as var.field: handed on whole
// to another function, which could then write or read fields out of sight, through a
// pointer, or as a member of something else. The index of the first such token, or `end`.
static size_t firstOtherUse(const std::vector<Token> &t, size_t begin, size_t end, const std::string &var) {
  for (size_t i = begin; i < end; ++i) {
    if (!isName(t[i], var)) continue;
    const bool ofAnother = i > 0 && (isSign(t[i - 1], ".") || isSign(t[i - 1], "->") || isSign(t[i - 1], "::"));
    const bool field = i + 2 < t.size() && isSign(t[i + 1], ".") && t[i + 2].kind == Token::NAME;
    if (ofAnother || !field) return i;
  }
  return end;
}

// True when the tokens from `begin` to `end` are an expression that this test takes fields
// from: it does not name `obj`, changes nothing, and has no comma outside of brackets (of
// what stands before such a comma, nothing would be written)
static bool plainExpression(const std::vector<Token> &t, size_t begin, size_t end) {
  static const char *const kNotPlain[] = {"=", "+=", "-=", "*=", "/=", "%=", "|=", "&=", "^=", "++", "--", "{", "}", ";"};
  if (begin >= end) return false;
  int depth = 0;
  for (size_t i = begin; i < end; ++i) {
    if (t[i].kind == Token::DIRECTIVE || isName(t[i], "obj")) return false;
    if (t[i].kind != Token::SIGN) continue;
    const std::string &sign = t[i].text;
    for (const char *notPlain : kNotPlain) {
      if (sign == notPlain) return false;
    }
    if (sign == "(" || sign == "[") ++depth;
    else if (sign == ")" || sign == "]") --depth;
    else if (sign == "," && depth == 0) return false;
  }
  return true;
}

template <size_t N>
static std::set<std::string> setOf(const char *const (&names)[N]) {
  return std::set<std::string>(names, names + N);
}

static std::string listed(const std::set<std::string> &names) {
  std::string out;
  for (const std::string &name : names) {
    if (!out.empty()) out += ", ";
    out += name;
  }
  return out;
}

// The members that `struct <type> {` declares as a `bool`: of such a member, "set or not" is
// the whole value. An array of them, a pointer or a function is none. False (and a failed
// check) when the sketch has not exactly one line `struct <type> {`, or the struct has
// something this test does not read.
static bool flagsOf(const std::string &sketch, const char *type, std::set<std::string> &flags) {
  flags.clear();
  const std::string head = std::string("struct ") + type + " {";
  std::vector<size_t> at;  // the brace of each such line
  size_t lineStart = 0;
  while (lineStart < sketch.size()) {
    size_t lineEnd = sketch.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = sketch.size();
    size_t end = lineEnd;
    while (end > lineStart && isBlank(sketch[end - 1])) --end;
    if (end - lineStart == head.size() && sketch.compare(lineStart, head.size(), head) == 0) at.push_back(end - 1);
    lineStart = lineEnd + 1;
  }
  check(at.size() == 1,
        "the sketch has %zu lines `%s`, and this test reads exactly one: it takes from the struct which "
        "fields are a `bool`. If the struct was renamed or its first line changed, change "
        "flash_save_fields_test.cpp with it.",
        at.size(), head.c_str());
  if (at.size() != 1) return false;
  std::vector<Token> all;
  std::string why;
  const bool read = tokensOfBody(sketch, at[0], all, why);
  check(read,
        "`struct %s` cannot be read by this test: it has %s. Write that another way, or teach "
        "flash_save_fields_test.cpp to read it.",
        type, why.c_str());
  if (!read) return false;

  // Its declarations one by one, without the struct's braces and without preprocessor lines
  std::vector<Token> t;
  for (size_t i = 1; i + 1 < all.size(); ++i) {
    if (all[i].kind != Token::DIRECTIVE) t.push_back(all[i]);
  }
  size_t begin = 0;
  while (begin < t.size()) {
    size_t end = begin;
    int depth = 0;
    for (; end < t.size(); ++end) {
      if (t[end].kind != Token::SIGN) continue;
      const std::string &sign = t[end].text;
      if (sign == "(" || sign == "[" || sign == "{") ++depth;
      else if (sign == ")" || sign == "]" || sign == "}") --depth;
      else if (sign == ";" && depth == 0) break;
    }
    // `bool name;`, also with an initial value, and `bool one, two;`
    if (isName(t[begin], "bool")) {
      depth = 0;
      for (size_t i = begin + 1; i < end; ++i) {
        if (t[i].kind == Token::SIGN) {
          const std::string &sign = t[i].text;
          if (sign == "(" || sign == "[" || sign == "{") ++depth;
          else if (sign == ")" || sign == "]" || sign == "}") --depth;
          continue;
        }
        const bool declared = t[i].kind == Token::NAME && depth == 0 && (i == begin + 1 || isSign(t[i - 1], ","));
        const bool alone = i + 1 >= end || isSign(t[i + 1], ",") || isSign(t[i + 1], "=");
        if (declared && alone) flags.insert(t[i].text);
      }
    }
    begin = end + 1;
  }
  return true;
}

// ---------------------------------------------------------------------------------------
// One file: its save function against its hash
// ---------------------------------------------------------------------------------------

struct SavedFile {
  const char *what;          // for the messages
  const char *saveFunction;
  const char *hashFunction;
  const char *recordType;    // the struct of a record
  const char *var;           // the record's name in both functions
  const char *array;         // where the records are
  const char *index;         // the name of the loop's index
  const char *loop;          // how both functions walk the records, in joined()'s form
  const char *declaration;   // how both get a record, first thing in the loop
  const char *skip;          // how both leave out a record that is not saved, right after
  const char *waitsFor;      // how long a reading of this file may wait
  std::set<std::string> readings;
  std::vector<KnownOrNot> knownOrNot;
};

// What the test took from the sketch for one file
struct FieldSets {
  std::set<std::string> saved;   // by a write's value, or as a flag by a condition alone
  std::set<std::string> hashed;  // by its value, or as known or not
};

struct Loop {
  size_t forAt = 0;      // the token `for`
  size_t bodyBegin = 0;  // the first token after the loop's opening brace
  size_t bodyEnd = 0;    // the brace that closes the loop
  size_t end = 0;        // the first token after that brace
};

// The loops among the tokens that begin as `head` says
static std::vector<Loop> loopsOf(const std::vector<Token> &t, const char *head) {
  std::vector<Loop> found;
  for (size_t i = 0; i + 1 < t.size(); ++i) {
    if (!isName(t[i], "for") || !isSign(t[i + 1], "(")) continue;
    const size_t close = closing(t, i + 1, t.size());
    if (close + 1 >= t.size() || !isSign(t[close + 1], "{")) continue;
    if (joined(t, i, close + 2) != head) continue;
    const size_t bodyClose = closing(t, close + 1, t.size());
    if (bodyClose == t.size()) continue;
    Loop loop;
    loop.forAt = i;
    loop.bodyBegin = close + 2;
    loop.bodyEnd = bodyClose;
    loop.end = bodyClose + 1;
    found.push_back(loop);
  }
  return found;
}

// A function as far as both kinds are read alike: its tokens, its loop over the records and
// the loop's statements
struct FunctionRead {
  std::vector<Token> tokens;
  Loop loop;
  std::vector<Statement> statements;
};

// The tokens of the one definition of `name`. False (and a failed check) when there is not
// exactly one, or it has something this test does not read.
static bool oneFunction(const std::string &sketch, const char *name, std::vector<Token> &tokens) {
  const std::vector<size_t> at = definitionsOf(sketch, name);
  check(at.size() == 1,
        "the sketch has %zu definitions of %s() that begin with \"static \" and end with \" %s() {\", and "
        "this test reads exactly one. If the function was renamed or its first line changed, change "
        "flash_save_fields_test.cpp with it.",
        at.size(), name, name);
  if (at.size() != 1) return false;
  std::string why;
  const bool read = tokensOfBody(sketch, at[0], tokens, why);
  check(read,
        "%s() cannot be read by this test: it has %s. Write that another way, or teach "
        "flash_save_fields_test.cpp to read it.",
        name, why.c_str());
  return read;
}

// Reads what a save function and a hash have alike: one loop over the records, which gets
// its record in its first statement and leaves out the records that are not saved in its
// second, and in which the record is used only as rec.field. Then `rec.field` means the
// same field in both functions, the same records are left out of both, and no record is
// reached in a way this test does not see. False, with failed checks, when it is not so.
static bool readRecordsLoop(const std::string &sketch, const SavedFile &file, const char *fn, FunctionRead &read) {
  if (!oneFunction(sketch, fn, read.tokens)) return false;
  const std::vector<Token> &t = read.tokens;

  const std::vector<Loop> loops = loopsOf(t, file.loop);
  check(loops.size() == 1,
        "%s() has %zu loops that begin with `%s`, and this test reads exactly one: the loop over the "
        "records. If the loop changed, change flash_save_fields_test.cpp with it.",
        fn, loops.size(), file.loop);
  if (loops.size() != 1) return false;
  read.loop = loops[0];

  std::string why;
  const bool statementsRead = readStatements(t, read.loop.bodyBegin, read.loop.bodyEnd, read.statements, why);
  check(statementsRead,
        "%s() has something in its loop over the records that this test does not read: %s. Write it "
        "another way, or teach flash_save_fields_test.cpp to read it.",
        fn, why.c_str());
  if (!statementsRead) return false;

  const std::vector<Statement> &s = read.statements;
  const bool declared = s.size() >= 1 && joined(t, s[0].begin, s[0].end) == file.declaration;
  const bool skips = s.size() >= 2 && joined(t, s[1].begin, s[1].end) == file.skip;
  check(declared,
        "%s() no longer gets its record as `%s`, first thing in its loop. This test reads the fields of "
        "`%s` in it: change flash_save_fields_test.cpp with the function.",
        fn, file.declaration, file.var);
  check(skips,
        "%s() no longer leaves out a record with `%s`, right after it got the record. %s() and %s() have "
        "to leave out the same records, and no others.",
        fn, file.skip, file.saveFunction, file.hashFunction);
  if (!declared || !skips) return false;

  // From here to the loop's end the record is used only as rec.field
  const size_t after = s[0].end;
  const size_t other = firstOtherUse(t, after, read.loop.bodyEnd, file.var);
  const bool inSight = other == read.loop.bodyEnd;
  check(inSight,
        "%s() uses `%s` other than as %s.field, in the line: %s\nThis test reads only the fields that the "
        "function itself names. If another function now writes or reads some of them, teach "
        "flash_save_fields_test.cpp to read that one too.",
        fn, file.var, file.var, inSight ? "" : lineOf(sketch, t[other]).c_str());

  // And no record is reached another way: the array is named in that first statement alone,
  // the index in the loop's head and there, the record's name nowhere outside the loop
  size_t stray = t.size();
  const char *where = "";
  for (size_t i = 0; i < t.size() && stray == t.size(); ++i) {
    if ((i >= read.loop.forAt && i < after) || t[i].kind != Token::NAME) continue;
    const bool inLoop = i >= after && i < read.loop.end;
    if (t[i].text == file.array) {
      stray = i;
      where = inLoop ? "a second time in its loop over the records" : "outside its loop over the records";
    } else if (inLoop && t[i].text == file.index) {
      stray = i;
      where = "in its loop, after it got its record";
    } else if (!inLoop && t[i].text == file.var) {
      stray = i;
      where = "outside its loop over the records";
    }
  }
  const bool oneWay = stray == t.size();
  check(oneWay,
        "%s() names `%s` %s, in the line: %s\nThis test reads the records only as the loop gets them, "
        "`%s`, and the fields of `%s` only in that loop: a record that is reached another way is out of "
        "its sight. Teach flash_save_fields_test.cpp the new shape.",
        fn, oneWay ? "" : t[stray].text.c_str(), where, oneWay ? "" : lineOf(sketch, t[stray]).c_str(),
        file.declaration, file.var);
  return inSight && oneWay;
}

// What a save function's loop holds, as far as it is read
struct SaveRead {
  struct Condition {
    size_t begin;
    size_t end;
    int line;
  };
  std::set<std::string> written;       // the fields that a write's value names
  std::map<std::string, int> keys;     // how often each key is written
  std::vector<Condition> conditions;   // of every `if`
  bool shapes = true;                  // every statement was one this test knows
};

// Reads one statement of a save function's loop after the record's entry is made: a write,
// or an `if` around writes. Returns how many writes it holds.
static int readSaveStatement(const SavedFile &file, const std::vector<Token> &t, const Statement &s, SaveRead &read) {
  const char *fn = file.saveFunction;
  const int line = t[s.begin].line;
  if (s.kind == Statement::BLOCK) {
    int writes = 0;
    for (const Statement &inner : s.then) writes += readSaveStatement(file, t, inner, read);
    return writes;
  }
  if (s.kind == Statement::IF) {
    const std::string condition = joined(t, s.condBegin, s.condEnd);
    const bool plain = plainExpression(t, s.condBegin, s.condEnd);
    check(plain,
          "%s() has a condition that this test does not read, in line %d: `if(%s)`\n  A condition around a "
          "write may not name `obj`, may not change anything and has no comma outside of brackets.",
          fn, line, condition.c_str());
    int writes = 0;
    for (const Statement &inner : s.then) writes += readSaveStatement(file, t, inner, read);
    for (const Statement &inner : s.orElse) writes += readSaveStatement(file, t, inner, read);
    check(writes > 0,
          "%s() has a condition that decides no write, in line %d: `if(%s)`\n  This test takes a field "
          "that only a condition names for saved when the condition decides a write. If the write was "
          "taken out, take out the condition too.",
          fn, line, condition.c_str());
    if (!plain || writes == 0) read.shapes = false;
    SaveRead::Condition c;
    c.begin = s.condBegin;
    c.end = s.condEnd;
    c.line = line;
    read.conditions.push_back(c);
    return writes;
  }
  // A write: obj["key"] = <value>;
  const size_t b = s.begin;
  const bool write = s.end - b >= 7 && isName(t[b], "obj") && isSign(t[b + 1], "[") && t[b + 2].kind == Token::STRING &&
                     isSign(t[b + 3], "]") && isSign(t[b + 4], "=") && plainExpression(t, b + 5, s.end - 1);
  check(write,
        "%s() has a statement in its loop that this test does not read, in line %d: `%s`\n  After the "
        "record's entry is made, the test knows a write, `obj[\"key\"] = <value>;`, and `if (<condition>)`, "
        "with or without `else`, around writes. A value may not name `obj`, may not change anything and "
        "has no comma outside of brackets. If the function is to save a field another way, or to leave "
        "out other records, teach flash_save_fields_test.cpp that.",
        fn, line, joined(t, s.begin, s.end).c_str());
  if (!write) {
    read.shapes = false;
    return 0;
  }
  const int times = ++read.keys[t[b + 2].text];
  check(times == 1,
        "%s() writes obj[%s] a second time, in line %d. The later write takes the earlier one's place in "
        "the file, and this test would count the fields of both as saved. Teach "
        "flash_save_fields_test.cpp which of the two counts.",
        fn, t[b + 2].text.c_str(), line);
  if (times != 1) read.shapes = false;
  for (const std::string &field : fieldsIn(t, b + 5, s.end - 1, file.var)) read.written.insert(field);
  return 1;
}

// Holds a file's two lists against each other. True when both functions were read to their
// ends, so that the lists were compared at all (whatever the comparison said).
static bool checkFile(const std::string &sketch, const SavedFile &file, FieldSets *sets) {
  FunctionRead save, hash;
  const bool saveRead = readRecordsLoop(sketch, file, file.saveFunction, save);
  const bool hashRead = readRecordsLoop(sketch, file, file.hashFunction, hash);
  std::set<std::string> flags;  // the record's fields that are a `bool`
  const bool structRead = flagsOf(sketch, file.recordType, flags);
  if (!saveRead || !hashRead || !structRead) return false;
  const std::string var = file.var;
  bool shapes = true;

  // The hash: only its loop feeds it, and nothing leaves it early
  std::set<std::string> hashedByValue;     // h.text(rec.field); and the like
  std::map<std::string, int> hashedKnown;  // read as known or not, and how often
  {
    const std::vector<Token> &t = hash.tokens;
    const std::string begins = joined(t, 0, hash.loop.forAt);
    const std::string ends = joined(t, hash.loop.end, t.size());
    const bool whole = begins == kHashBegins && ends == kHashEnds;
    check(whole,
          "%s() is no longer `%s`, then its loop over the records, then `%s`: it has `%s` before the loop "
          "and `%s` after it. This test reads a hash that the loop alone feeds. Teach "
          "flash_save_fields_test.cpp what was added.",
          file.hashFunction, kHashBegins, kHashEnds, begins.c_str(), ends.c_str());
    if (!whole) shapes = false;

    for (size_t n = 2; n < hash.statements.size(); ++n) {
      const Statement &s = hash.statements[n];
      const size_t b = s.begin;
      const std::string text = joined(t, s.begin, s.end);
      const bool byValue = s.kind == Statement::SIMPLE && s.end - b == 9 && isName(t[b], "h") && isSign(t[b + 1], ".") &&
                           (isName(t[b + 2], "text") || isName(t[b + 2], "number") || isName(t[b + 2], "flag")) &&
                           isSign(t[b + 3], "(") && isName(t[b + 4], var) && isSign(t[b + 5], ".") &&
                           t[b + 6].kind == Token::NAME && isSign(t[b + 7], ")") && isSign(t[b + 8], ";");
      const KnownOrNot *known = nullptr;  // the form it is
      const KnownOrNot *meant = nullptr;  // the field of such a form that it names
      const std::set<std::string> named = fieldsIn(t, s.begin, s.end, var);
      for (const KnownOrNot &k : file.knownOrNot) {
        if (text == k.readAs) known = &k;
        if (named.count(k.field) == 1) meant = &k;
      }
      if (byValue) {
        hashedByValue.insert(t[b + 6].text);
        // h.flag() keeps only "set or not": that is the whole value of a bool, and of nothing else
        const bool lossless = !isName(t[b + 2], "flag") || flags.count(t[b + 6].text) == 1;
        check(lossless,
              "%s() reads %s.%s with h.flag(), in line %d, which keeps only whether a value is set, and "
              "`struct %s` does not declare %s as a `bool`: a change of its value would not change the "
              "hash.\n  Read a number with h.number() and a text with h.text(). If only whether the value "
              "is known must be right after a restart, name that form in flash_save_fields_test.cpp, as "
              "for the fields that are read as known or not.",
              file.hashFunction, file.var, t[b + 6].text.c_str(), t[b].line, file.recordType, t[b + 6].text.c_str());
        if (!lossless) shapes = false;
      } else if (known != nullptr) {
        ++hashedKnown[known->field];
      } else {
        shapes = false;
      }
      if (!byValue && known == nullptr && meant != nullptr) {
        check(false,
              "%s() is to read %s.%s only as known or not, as `%s` and nowhere else: its value is a reading "
              "that every report changes. It has `%s` in line %d.",
              file.hashFunction, file.var, meant->field, meant->readAs, text.c_str(), t[b].line);
      } else {
        check(byValue || known != nullptr,
              "%s() has a statement in its loop that this test does not read, in line %d: `%s`\n  The test "
              "knows `h.text(%s.field);`, `h.number(%s.field);`, `h.flag(%s.field);` and the forms it names "
              "as known or not: only these make a field one that the hash reads. If the hash is to read a "
              "field another way, or to leave out other records, teach flash_save_fields_test.cpp that.",
              file.hashFunction, t[b].line, text.c_str(), file.var, file.var, file.var);
      }
    }
  }

  // The save function: an entry for the record, then writes and conditions around them
  SaveRead saveLoop;
  std::set<std::string> savedAsFlag;  // named by no write's value, and by a condition that is the field alone
  {
    const std::vector<Token> &t = save.tokens;
    const std::vector<Statement> &s = save.statements;
    const bool entry = s.size() >= 3 && joined(t, s[2].begin, s[2].end) == kSaveEntry;
    check(entry,
          "%s() no longer makes a record's entry as `%s`, right after the line that leaves a record out. "
          "This test reads the writes to `obj` that follow: change flash_save_fields_test.cpp with the "
          "function.",
          file.saveFunction, kSaveEntry);
    if (!entry) shapes = false;
    for (size_t n = 3; n < s.size(); ++n) readSaveStatement(file, t, s[n], saveLoop);
    if (!saveLoop.shapes) shapes = false;

    for (const SaveRead::Condition &c : saveLoop.conditions) {
      const std::string condition = joined(t, c.begin, c.end);
      for (const std::string &field : fieldsIn(t, c.begin, c.end, var)) {
        if (saveLoop.written.count(field) == 1) continue;  // the condition decides whether it is written
        const bool alone = condition == var + "." + field || condition == "!" + var + "." + field;
        check(alone,
              "%s() names %s.%s in a condition, in line %d: `if(%s)`, and writes its value nowhere.\n  This "
              "test takes such a field for saved only when the condition is the field alone, `if (%s.%s)`: "
              "a flag that the condition itself saves. If the field's write was taken out, take the field "
              "out of the condition too.",
              file.saveFunction, file.var, field.c_str(), c.line, condition.c_str(), file.var, field.c_str());
        const bool flag = flags.count(field) == 1;
        check(!alone || flag,
              "%s() saves %s.%s only as set or not: `if(%s)` decides a write, in line %d, and no write "
              "holds the field's value. `struct %s` does not declare %s as a `bool`, so a change of its "
              "value that leaves it set would not be saved. Write the value, or take the field out of the "
              "condition.",
              file.saveFunction, file.var, field.c_str(), condition.c_str(), c.line, file.recordType, field.c_str());
        if (alone && flag) {
          savedAsFlag.insert(field);
        } else {
          shapes = false;
        }
      }
    }
  }

  // With a statement that was not read, the lists would be short of what it holds
  if (!shapes) return false;

  std::set<std::string> saved = saveLoop.written;
  saved.insert(savedAsFlag.begin(), savedAsFlag.end());
  std::set<std::string> hashed = hashedByValue;
  for (const auto &known : hashedKnown) hashed.insert(known.first);
  if (sets != nullptr) {
    sets->saved = saved;
    sets->hashed = hashed;
  }
  // A saved field is in the hash, or it is a reading
  std::set<std::string> savedReadings;
  for (const std::string &field : saved) {
    const bool inHash = hashed.count(field) == 1;
    const bool reading = file.readings.count(field) == 1;
    if (reading) savedReadings.insert(field);
    check(inHash || reading,
          "%s() saves %s.%s, which %s() does not read and which this test does not know as a reading.\n"
          "  As it stands, a change of that field alone is saved up to %s late, and a restart before\n"
          "  that takes it back.\n"
          "  - If a restart must not take a change of it back (a name, a setting, an alarm state, a\n"
          "    time that a decision goes by), let %s() read it.\n"
          "  - If the client's next report brings it again (a measured value, its time), name it as a\n"
          "    reading in tests/host/flash_save/flash_save_fields_test.cpp.",
          file.saveFunction, file.var, field.c_str(), file.hashFunction, file.waitsFor, file.hashFunction);
    check(!(inHash && reading),
          "%s() reads %s.%s, and this test names that field as a reading. A reading in the hash makes "
          "every report a save that may not wait, which is the wear this hash is there to avoid. Take "
          "it out of the hash, or out of the readings in flash_save_fields_test.cpp if a restart must "
          "not take it back.",
          file.hashFunction, file.var, field.c_str());
  }

  // The hash reads nothing that is not saved
  for (const std::string &field : hashed) {
    check(saved.count(field) == 1,
          "%s() reads %s.%s, which %s() does not save. A change of it would ask for a save that puts "
          "the same text on the chip. Save the field, or take it out of the hash.",
          file.hashFunction, file.var, field.c_str(), file.saveFunction);
  }

  // What is read as "known or not" is read so, once
  for (const KnownOrNot &k : file.knownOrNot) {
    const auto read = hashedKnown.find(k.field);
    const bool so = read != hashedKnown.end() && read->second == 1 && hashedByValue.count(k.field) == 0;
    check(so,
          "%s() is to read %s.%s only as known or not, as `%s` and nowhere else: its value is a reading "
          "that every report changes.",
          file.hashFunction, file.var, k.field, k.readAs);
    check(saved.count(k.field) == 1, "%s() no longer saves %s.%s", file.saveFunction, file.var, k.field);
  }

  // A reading named here that the sketch does not save (a field of a pull request that is not
  // merged yet, or one that is gone) is no fault. It is said, so that the list can be tidied.
  std::set<std::string> notSaved;
  for (const std::string &field : file.readings) {
    if (saved.count(field) == 0) notSaved.insert(field);
  }

  if (gCollect == nullptr) {
    printf("%-22s %zu saved (%zu of them as a flag, by a condition alone): %zu in the hash (%zu of them only "
           "as known or not), %zu readings\n",
           file.what, saved.size(), savedAsFlag.size(), hashed.size(), hashedKnown.size(), savedReadings.size());
    if (!notSaved.empty()) {
      printf("%-22s named as readings here and not saved by this sketch: %s\n", "", listed(notSaved).c_str());
    }
  }
  return true;
}

// ---------------------------------------------------------------------------------------
// The test's own cases
// ---------------------------------------------------------------------------------------

// A small model of a record, its hash and its save function, with every form the reading
// knows: fields read by their value, one read as known or not (volts), one saved as a flag
// by a condition alone (removalPending), readings (level, voltsEpoch), a field that only a
// comment and a message name, and code around the loop. As it stands the reading has to pass
// it. Each case below changes it in one place.
static const char kModelSketch[] = R"MODEL(
struct ModelRecord {
  char clientUid[48];
  char label[24];
  uint8_t kind;          // not saved
  float level;           // a reading
  bool alarmActive;
  float volts;           // 0: not known
  double voltsEpoch;
  bool removalPending;   // saved by a condition alone
  bool muted;            // not saved
  char runtimeOnly[8];
};

static uint32_t modelKeyHash() {
  flashsave::Hash h;
  for (uint8_t i = 0; i < gModelCount; ++i) {
    const ModelRecord &rec = gModelRecords[i];
    if (rec.clientUid[0] == '\0') continue;  // not saved either
    h.text(rec.clientUid);
    h.text(rec.label);
    h.flag(rec.alarmActive);
    h.flag(rec.volts > 0.0f);
    h.flag(rec.removalPending);
  }
  return h.value;
}

static void saveModel() {
#ifdef FILESYSTEM_AVAILABLE
  if (gModelCount == 0) {
    return;
  }
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (uint8_t i = 0; i < gModelCount; ++i) {  // every record
    const ModelRecord &rec = gModelRecords[i];
    if (rec.clientUid[0] == '\0') continue;
    // rec.runtimeOnly is not saved
    JsonObject obj = arr.add<JsonObject>();
    obj["c"] = rec.clientUid;
    if (rec.label[0] != '\0') obj["n"] = rec.label;
    obj["l"] = rec.level;
    obj["a"] = rec.alarmActive;
    if (rec.volts > 0.0f) {
      obj["v"] = rec.volts;
      obj["ve"] = (uint32_t)rec.voltsEpoch;
    }
    if (rec.removalPending) {
      obj["rp"] = true;
    }
  }
  Serial.println(F("model saved, rec.runtimeOnly left out"));
  writeModel(doc);
#endif
}
)MODEL";

static const char *const kModelReadings[] = {"level", "voltsEpoch", "readingEpoch"};
static const char *const kModelSaved[] = {"clientUid", "label", "level", "alarmActive", "volts", "voltsEpoch", "removalPending"};
static const char *const kModelHashed[] = {"clientUid", "label", "alarmActive", "volts", "removalPending"};

struct OwnCase {
  const char *what;
  const char *from;   // a text that is in the model once
  const char *to;     // what stands there in this case
  const char *words;  // what the reading has to say of it, or nullptr when the change is no mistake
};

static const OwnCase kOwnCases[] = {
  // A line that leaves out other records than the other function's
  {"the save function's skip compares with another character", "== '\\0') continue;\n", "== 'X') continue;\n",
   "saveModel() no longer leaves out a record"},
  {"the hash's skip compares with another character", "== '\\0') continue;  //", "== 'X') continue;  //",
   "modelKeyHash() no longer leaves out a record"},
  {"a second skip in the hash", "h.text(rec.label);", "if (rec.kind == 1) continue;\n    h.text(rec.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a second skip in the save function", "obj[\"c\"] = rec.clientUid;",
   "if (rec.kind == 1) continue;\n    obj[\"c\"] = rec.clientUid;",
   "saveModel() has a statement in its loop that this test does not read"},
  {"the save function ends its loop early", "obj[\"l\"] = rec.level;", "if (rec.level < 0.0f) break;\n    obj[\"l\"] = rec.level;",
   "saveModel() has a statement in its loop that this test does not read"},
  // A saved field that is in neither list, however it is written
  {"a new saved field", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"o\"] = rec.owner;",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"a new saved field with blanks at the dot", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"o\"] = rec . owner;", "saves rec.owner, which modelKeyHash() does not read"},
  {"a new saved field with a line break and a comment at the dot", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"o\"] = rec  // whose it is\n        ./* */owner;",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"a new saved field in an else", "obj[\"rp\"] = true;\n    }",
   "obj[\"rp\"] = true;\n    } else {\n      obj[\"o\"] = rec.owner;\n    }",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"a new field saved as a flag", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    if (rec.muted) obj[\"m\"] = true;",
   "saves rec.muted, which modelKeyHash() does not read"},
  // A field taken out of the hash, or only seemingly in it
  {"the hash without the client's UID, which its skip still names", "    h.text(rec.clientUid);\n", "",
   "saves rec.clientUid, which modelKeyHash() does not read"},
  {"a hashed field's line made a comment", "h.text(rec.label);", "// h.text(rec.label);",
   "saves rec.label, which modelKeyHash() does not read"},
  {"a hashed field's line made a block comment", "h.text(rec.label);", "/* h.text(rec.label); */",
   "saves rec.label, which modelKeyHash() does not read"},
  {"a hashed field inside a string", "h.text(rec.label);", "h.text(\"rec.label\");",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a comment that takes the next line with it", "h.flag(rec.alarmActive);", "// the alarm \\\n    h.flag(rec.alarmActive);",
   "modelKeyHash() cannot be read by this test"},
  {"a hashed field read through a cast", "h.text(rec.label);", "h.text((const char *)rec.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a field handed to another hash", "h.text(rec.label);", "other.text(rec.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"another record's field in the hash", "h.text(rec.label);", "h.text(spare.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a text read with h.flag(), which keeps only whether it is set", "h.text(rec.label);", "h.flag(rec.label);",
   "modelKeyHash() reads rec.label with h.flag()"},
  {"a flag that became an array", "bool removalPending;", "bool removalPending[2];",
   "modelKeyHash() reads rec.removalPending with h.flag()"},
  {"a flag that became a pointer", "bool alarmActive;", "bool *alarmActive;", "modelKeyHash() reads rec.alarmActive with h.flag()"},
  // A reading in the hash, and the fields that are read as known or not
  {"a reading in the hash", "h.text(rec.label);", "h.text(rec.label);\n    h.number(rec.level);",
   "reads rec.level, and this test names that field as a reading"},
  {"known or not, read by its value as well, with a blank at the dot", "h.flag(rec.volts > 0.0f);",
   "h.flag(rec.volts > 0.0f);\n    h.number(rec .volts);", "rec.volts only as known or not"},
  {"known or not, read twice", "h.flag(rec.volts > 0.0f);", "h.flag(rec.volts > 0.0f);\n    h.flag(rec.volts > 0.0f);",
   "rec.volts only as known or not"},
  {"known or not, with another limit", "h.flag(rec.volts > 0.0f);", "h.flag(rec.volts > 5.0f);",
   "rec.volts only as known or not"},
  {"known or not, no longer in the hash", "    h.flag(rec.volts > 0.0f);\n", "", "rec.volts only as known or not"},
  // A hash that reads what is not saved, or what only seems to be saved
  {"the hash reads a field that is not saved", "h.text(rec.label);", "h.text(rec.label);\n    h.number(rec.runtimeOnly);",
   "reads rec.runtimeOnly, which saveModel() does not save"},
  {"the save function without the client's UID, which its skip still names", "    obj[\"c\"] = rec.clientUid;\n", "",
   "reads rec.clientUid, which saveModel() does not save"},
  {"a write is gone and its condition is left", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != '\\0') {\n    }", "saveModel() has a condition that decides no write"},
  {"a write is gone and its condition decides another write", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != '\\0') obj[\"n\"] = true;", "saveModel() names rec.label in a condition"},
  {"a field's write is gone and the block's condition still names it", "      obj[\"v\"] = rec.volts;\n", "",
   "saveModel() names rec.volts in a condition"},
  {"a flag's write is gone", "      obj[\"rp\"] = true;\n", "", "saveModel() has a condition that decides no write"},
  {"a number saved only as set or not", "if (rec.removalPending) {", "if (rec.kind) {",
   "saveModel() saves rec.kind only as set or not"},
  {"a flag's condition names more than the flag", "if (rec.removalPending) {", "if (rec.removalPending && rec.level > 0.0f) {",
   "saveModel() names rec.removalPending in a condition"},
  {"a key is written a second time", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"n\"] = \"\";",
   "saveModel() writes obj[\"n\"] a second time"},
  {"a comma after a write's value", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level, rec.owner;",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a write's value changes something on its way", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = gLastAlarm = rec.alarmActive;",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a write's value is taken from the entry itself", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = obj[\"c\"];",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a write hidden in a condition", "if (rec.volts > 0.0f) {", "if (obj[\"o\"].set(rec.owner)) {",
   "saveModel() has a condition that this test does not read"},
  {"the record's entry is emptied again", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = rec.alarmActive;\n    obj.clear();",
   "saveModel() has a statement in its loop that this test does not read"},
  {"the record's entry is made another way", "JsonObject obj = arr.add<JsonObject>();", "JsonObject obj = other.add<JsonObject>();",
   "saveModel() no longer makes a record's entry as"},
  {"a write that the preprocessor takes out", "obj[\"l\"] = rec.level;", "#if 0\n    obj[\"l\"] = rec.level;\n#endif",
   "that this test does not read: a preprocessor line"},
  {"a write to another object", "obj[\"l\"] = rec.level;", "side[\"l\"] = rec.level;",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a comparison where a write was", "obj[\"l\"] = rec.level;", "obj[\"l\"] == rec.level;",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a loop inside the loop", "obj[\"l\"] = rec.level;", "for (int k = 0; k < 2; ++k) obj[\"l\"] = rec.level;",
   "saveModel() has something in its loop over the records that this test does not read"},
  // What a compiler reads another way than this test would
  {"a raw string that holds a quote, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"x\"] = R\"(\")\"; obj[\"o\"] = rec.owner; //\"\n    ;",
   "saveModel() cannot be read by this test"},
  {"a comment that ends at a carriage return, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  // the level\r    obj[\"o\"] = rec.owner;", "saveModel() cannot be read by this test"},
  {"a comment whose end is split over two lines, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level *\\\n/ obj[\"o\"] = rec.owner;  /* and whose it is */",
   "saveModel() cannot be read by this test"},
  {"a comment whose end is split at a carriage return, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level *\\\r/ obj[\"o\"] = rec.owner;  /* and whose it is */",
   "saveModel() cannot be read by this test"},
  {"numbers with a ' between their digits, and a write between them", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level * 1'000; obj[\"o\"] = rec.owner; obj[\"m\"] = 2'000;",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"strings that end with a backslash, and a write between them", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"\\\\\"; obj[\"o\"] = rec.owner; obj[\"r\"] = \"\\\\\";",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"braces written as digraphs", "if (rec.removalPending) {\n      obj[\"rp\"] = true;\n    }",
   "if (rec.removalPending) <%\n      obj[\"rp\"] = true;\n    %>", "saveModel() cannot be read by this test"},
  // Fields and records out of the test's sight
  {"the record is taken from another array", "gModelRecords[i];\n    if (rec.clientUid[0] == '\\0') continue;\n",
   "gSpareRecords[i];\n    if (rec.clientUid[0] == '\\0') continue;\n", "saveModel() no longer gets its record as"},
  {"the record handed to another function, in the save function", "obj[\"l\"] = rec.level;", "writeLevel(obj, rec);",
   "saveModel() uses `rec` other than as rec.field"},
  {"the record handed to another function, in the hash", "h.text(rec.label);", "hashNames(h, rec);",
   "modelKeyHash() uses `rec` other than as rec.field"},
  {"a field through a pointer", "obj[\"l\"] = rec.level;", "obj[\"l\"] = (&rec)->level;",
   "saveModel() uses `rec` other than as rec.field"},
  {"a member of something else that has the record's name", "obj[\"l\"] = rec.level;", "obj[\"l\"] = gSpare.rec.level;",
   "saveModel() uses `rec` other than as rec.field"},
  {"the loop's index handed on", "obj[\"l\"] = rec.level;", "obj[\"l\"] = levelOf(i);", "saveModel() names `i` in its loop"},
  {"another record's field in the loop", "obj[\"l\"] = rec.level;", "obj[\"l\"] = gModelRecords[0].level;",
   "saveModel() names `gModelRecords` a second time in its loop"},
  {"a record's field saved outside the loop", "writeModel(doc);", "doc[\"first\"] = gModelRecords[0].owner;\n  writeModel(doc);",
   "saveModel() names `gModelRecords` outside its loop"},
  {"a record under the same name outside the loop", "writeModel(doc);",
   "const ModelRecord &rec = firstModel();\n  doc[\"first\"] = rec.owner;\n  writeModel(doc);",
   "saveModel() names `rec` outside its loop"},
  {"a field whose name has a character that is not read", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level$raw;",
   "saveModel() cannot be read by this test"},
  {"a field whose name is written with an escape", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.l\\u0065vel;",
   "saveModel() cannot be read by this test"},
  {"a new field whose name goes on with a character outside ASCII", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"o\"] = rec.level\xc3\xa9;", "saveModel() cannot be read by this test"},
  // The record's struct, the functions and their loops
  {"the record's struct is renamed", "struct ModelRecord {", "struct ModelRecordV2 {", "0 lines `struct ModelRecord {`"},
  {"the record's struct is there twice", "struct ModelRecord {", "struct ModelRecord {\n};\nstruct ModelRecord {",
   "2 lines `struct ModelRecord {`"},
  {"the loop takes every second record", "++i) {  // every record", "i += 2) {  // every record",
   "saveModel() has 0 loops that begin with"},
  {"the loop's head with two signs for one", "++i) {  // every record", "+ +i) {  // every record",
   "saveModel() has 0 loops that begin with"},
  {"a second loop over the records", "writeModel(doc);",
   "for (uint8_t i = 0; i < gModelCount; ++i) {\n    doc.add(i);\n  }\n  writeModel(doc);",
   "saveModel() has 2 loops that begin with"},
  {"the hash returns before its loop", "flashsave::Hash h;", "flashsave::Hash h;\n  if (gModelCount > 8) return 0;",
   "modelKeyHash() is no longer"},
  {"the hash is fed after its loop", "return h.value;", "h.number(gModelCount);\n  return h.value;", "modelKeyHash() is no longer"},
  {"the hash is renamed", "static uint32_t modelKeyHash() {", "static uint32_t modelHash() {", "0 definitions of modelKeyHash()"},
  {"the save function is there twice", "static void saveModel() {", "static void saveModel() {\n}\nstatic void saveModel() {",
   "2 definitions of saveModel()"},
  {"the save function takes an argument", "static void saveModel() {", "static void saveModel(bool force) {",
   "0 definitions of saveModel()"},

  // No mistakes: the reading has to pass these
  {"other blanks and line breaks in the hash", "h.flag(rec.volts > 0.0f);", "h . flag ( rec.volts\n        >0.0f ) ;", nullptr},
  {"a write over two lines, with a comment between", "obj[\"l\"] = rec.level;", "obj[\"l\"] =  // the level\n        rec . level;",
   nullptr},
  {"a call and a cast around a saved field", "obj[\"l\"] = rec.level;", "obj[\"l\"] = roundf((float)rec.level * 10.0f) / 10.0f;",
   nullptr},
  {"the hash's lines in another order", "h.text(rec.label);\n    h.flag(rec.alarmActive);",
   "h.flag(rec.alarmActive);\n    h.text(rec.label);", nullptr},
  {"an else that writes too", "obj[\"rp\"] = true;\n    }",
   "obj[\"rp\"] = true;\n    } else {\n      obj[\"kept\"] = true;\n    }", nullptr},
  {"a flag saved when it is not set", "if (rec.removalPending) {", "if (!rec.removalPending) {", nullptr},
  {"flags declared in one line, with their first values", "bool removalPending;",
   "bool spare = true, removalPending = false;", nullptr},
  {"a condition inside a condition", "obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.voltsEpoch > 0.0) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;", nullptr},
  {"a reading that the test names and the model did not save", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    if (rec.readingEpoch > 0.0) obj[\"re\"] = (uint32_t)rec.readingEpoch;", nullptr},
  {"a field only a comment names", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;  // rec.owner is not saved", nullptr},
  {"a string that holds quotes and what looks like a write", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"\\\"; obj[\\\"o\\\"] = rec.owner; //\";", nullptr},
  {"the save function returns a value", "static void saveModel() {", "static bool saveModel() {", nullptr},
  {"other code before the loop", "if (gModelCount == 0) {", "if (!gReady || gModelCount == 0) {", nullptr},
};

// `text` with `from`, which has to be in it once, replaced by `to`
static std::string changed(const std::string &text, const char *from, const char *to, bool &once) {
  const std::string old = from;
  const size_t at = text.find(old);
  once = at != std::string::npos && text.find(old, at + 1) == std::string::npos;
  if (!once) return text;
  return text.substr(0, at) + to + text.substr(at + old.size());
}

static void ownCases() {
  SavedFile model;
  model.what = "the model";
  model.saveFunction = "saveModel";
  model.hashFunction = "modelKeyHash";
  model.recordType = "ModelRecord";
  model.var = "rec";
  model.array = "gModelRecords";
  model.index = "i";
  model.loop = "for(uint8_t i=0;i<gModelCount;++i){";
  model.declaration = "const ModelRecord&rec=gModelRecords[i];";
  model.skip = "if(rec.clientUid[0]=='\\0')continue;";
  model.waitsFor = "an hour";
  model.readings = setOf(kModelReadings);
  model.knownOrNot.push_back({"volts", "h.flag(rec.volts>0.0f);"});

  // As it stands, with the fields that are there and no others
  {
    Collected collected;
    FieldSets sets;
    gCollect = &collected;
    const bool compared = checkFile(kModelSketch, model, &sets);
    gCollect = nullptr;
    check(compared && collected.failures == 0 && sets.saved == setOf(kModelSaved) && sets.hashed == setOf(kModelHashed),
          "the test's own model has to pass as it stands, with %s saved and %s in the hash. The reading "
          "took %s for saved and %s for hashed, and said: %s",
          listed(setOf(kModelSaved)).c_str(), listed(setOf(kModelHashed)).c_str(), listed(sets.saved).c_str(),
          listed(sets.hashed).c_str(), collected.failures == 0 ? "nothing" : collected.said.c_str());
  }

  int mistakes = 0;
  int none = 0;
  for (const OwnCase &c : kOwnCases) {
    bool once = false;
    const std::string sketch = changed(kModelSketch, c.from, c.to, once);
    check(once, "the test's own case \"%s\": the text it changes is not in the model exactly once", c.what);
    if (!once) continue;
    Collected collected;
    gCollect = &collected;
    checkFile(sketch, model, nullptr);
    gCollect = nullptr;
    if (c.words != nullptr) {
      ++mistakes;
      check(collected.failures > 0 && collected.said.find(c.words) != std::string::npos,
            "the test's own case \"%s\" is a mistake, and the reading has to fail it with the words \"%s\". "
            "It said: %s",
            c.what, c.words, collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
    } else {
      ++none;
      check(collected.failures == 0,
            "the test's own case \"%s\" is no mistake, and the reading has to pass it. It said: %s", c.what,
            collected.said.c_str());
    }
  }

  // A new field in both lists is no mistake either (two places of the model change)
  {
    bool once = false, twice = false;
    std::string sketch =
        changed(kModelSketch, "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"o\"] = rec.owner;", once);
    sketch = changed(sketch, "h.text(rec.label);", "h.text(rec.label);\n    h.text(rec.owner);", twice);
    Collected collected;
    FieldSets sets;
    gCollect = &collected;
    checkFile(sketch, model, &sets);
    gCollect = nullptr;
    ++none;
    check(once && twice && collected.failures == 0 && sets.saved.count("owner") == 1 && sets.hashed.count("owner") == 1,
          "the test's own case \"a new field in both lists\" is no mistake, and the reading has to pass it. "
          "It said: %s",
          collected.said.c_str());
  }

  // A NUL character cannot stand in a case's text above, so these two put one in, where the
  // `@` is. With a NUL after the backslash at a line's end a compiler still joins the next
  // line to it: the first comment goes on in that line, and the second one ends there, before
  // a write.
  static const char *const kWithNul[] = {
    "obj[\"l\"] = rec.level;  // the level \\@\n    obj[\"o\"] = rec.owner;",
    "obj[\"l\"] = rec.level;  /* the level *\\@\n/ obj[\"o\"] = rec.owner;  /* and whose it is */",
  };
  for (const char *to : kWithNul) {
    static const char kWords[] = "saveModel() cannot be read by this test: it has a NUL character";
    bool once = false;
    std::string sketch = changed(kModelSketch, "obj[\"l\"] = rec.level;", to, once);
    const size_t at = sketch.find('@');
    if (at != std::string::npos) sketch[at] = '\0';
    Collected collected;
    gCollect = &collected;
    checkFile(sketch, model, nullptr);
    gCollect = nullptr;
    ++mistakes;
    check(once && at != std::string::npos && collected.failures > 0 && collected.said.find(kWords) != std::string::npos,
          "the test's own case \"a NUL character after the backslash at a line's end, in a comment\" is a "
          "mistake, and the reading has to fail it with the words \"%s\". It said: %s",
          kWords, collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
  }

  printf("%-22s a small model of the two functions, changed in one place each: %d mistakes that have to "
         "fail, %d changes that are none\n",
         "the reading itself", mistakes, none);
}

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : SERVER_SKETCH;
  std::string sketch;
  if (!readFile(path, sketch) || sketch.empty()) {
    fprintf(stderr, "cannot read the server sketch: %s\n", path);
    return 2;
  }

  // First the reading itself: where it is wrong, what it says of the sketch is worth nothing
  ownCases();

  SavedFile registry;
  registry.what = "sensor registry";
  registry.saveFunction = "saveSensorRegistry";
  registry.hashFunction = "sensorRegistryKeyHash";
  registry.recordType = "SensorRecord";
  registry.var = "rec";
  registry.array = "gSensorRecords";
  registry.index = "i";
  registry.loop = "for(uint8_t i=0;i<gSensorRecordCount;++i){";
  registry.declaration = "const SensorRecord&rec=gSensorRecords[i];";
  registry.skip = "if(rec.clientUid[0]=='\\0')continue;";
  registry.waitsFor = "an hour";
  registry.readings = setOf(kRegistryReadings);

  SavedFile metadata;
  metadata.what = "client metadata";
  metadata.saveFunction = "saveClientMetadataCache";
  metadata.hashFunction = "clientMetadataKeyHash";
  metadata.recordType = "ClientMetadata";
  metadata.var = "meta";
  metadata.array = "gClientMetadata";
  metadata.index = "i";
  metadata.loop = "for(uint8_t i=0;i<gClientMetadataCount;++i){";
  metadata.declaration = "const ClientMetadata&meta=gClientMetadata[i];";
  metadata.skip = "if(meta.clientUid[0]=='\\0')continue;";
  metadata.waitsFor = "six hours";
  metadata.readings = setOf(kMetadataReadings);
  for (const KnownOrNot &k : kMetadataKnownOrNot) metadata.knownOrNot.push_back(k);

  checkFile(sketch, registry, nullptr);
  checkFile(sketch, metadata, nullptr);

  printf("%-22s %s\n", "the saved fields", gFailures == 0 ? "ok" : "FAILED");
  printf("%ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
