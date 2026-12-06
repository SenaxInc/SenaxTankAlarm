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
// The sketch is read as text because the four functions are part of it: they cannot be
// compiled without the rest. `make test` passes the sketch's path (SERVER_SKETCH). A path
// given as the program's first argument is read instead.

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <set>
#include <string>
#include <vector>

#ifndef SERVER_SKETCH
#error "SERVER_SKETCH is not defined: build this test with the suite's Makefile"
#endif

static long gChecks = 0;
static long gFailures = 0;

#define CHECK_MSG(cond, ...)                \
  do {                                      \
    ++gChecks;                              \
    if (!(cond)) {                          \
      ++gFailures;                          \
      fprintf(stderr, "FAILED: ");          \
      fprintf(stderr, __VA_ARGS__);         \
      fprintf(stderr, "\n");                \
    }                                       \
  } while (0)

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
// at all must be right after a restart. Each is given as the hash has to read it, without
// its spaces.
struct KnownOrNot {
  const char *field;
  const char *readAs;
};
static const KnownOrNot kMetadataKnownOrNot[] = {
  {"vinVoltage", "h.flag(meta.vinVoltage>0.0f);"},
  {"signalBars", "h.flag(meta.signalBars>=0);"},
};

// ---------------------------------------------------------------------------------------
// Reading the sketch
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

// The code of a function, from the brace at `open` to the brace that closes it. Comments are
// left out, and so is what stands inside string and character literals (their quotes stay),
// so that a field named in a comment or in a message is not taken for one that is used.
// False when the closing brace is not found.
static bool codeOfBody(const std::string &sketch, size_t open, std::string &code) {
  enum State { CODE, LINE_COMMENT, BLOCK_COMMENT, STRING, CHARACTER, RAW_STRING };
  State state = CODE;
  std::string rawEnd;  // what ends the raw string being read: )delimiter"
  int depth = 0;
  code.clear();
  for (size_t i = open; i < sketch.size(); ++i) {
    const char c = sketch[i];
    const char next = (i + 1 < sketch.size()) ? sketch[i + 1] : '\0';
    switch (state) {
      case CODE:
        if (c == '/' && next == '/') {
          state = LINE_COMMENT;
          ++i;
        } else if (c == '/' && next == '*') {
          state = BLOCK_COMMENT;
          ++i;
        } else if (c == 'R' && next == '"' && (i == 0 || !isNameChar(sketch[i - 1]))) {
          const size_t paren = sketch.find('(', i + 2);
          if (paren == std::string::npos) return false;
          rawEnd = ")" + sketch.substr(i + 2, paren - (i + 2)) + "\"";
          state = RAW_STRING;
          code += "\"";
          i = paren;
        } else if (c == '"') {
          state = STRING;
          code += c;
        } else if (c == '\'') {
          state = CHARACTER;
          code += c;
        } else {
          code += c;
          if (c == '{') {
            ++depth;
          } else if (c == '}') {
            if (--depth == 0) return true;
          }
        }
        break;
      case LINE_COMMENT:
        if (c == '\n') {
          state = CODE;
          code += c;
        }
        break;
      case BLOCK_COMMENT:
        if (c == '*' && next == '/') {
          state = CODE;
          code += ' ';
          ++i;
        } else if (c == '\n') {
          code += c;
        }
        break;
      case STRING:
      case CHARACTER:
        if (c == '\\') {
          ++i;  // the character after a backslash ends nothing
        } else if (c == (state == STRING ? '"' : '\'')) {
          state = CODE;
          code += c;
        } else if (c == '\n') {
          return false;  // a literal does not go over the end of a line
        }
        break;
      case RAW_STRING:
        if (sketch.compare(i, rawEnd.size(), rawEnd) == 0) {
          state = CODE;
          code += "\"";
          i += rawEnd.size() - 1;
        } else if (c == '\n') {
          code += c;
        }
        break;
    }
  }
  return false;
}

static std::string withoutSpaces(const std::string &text) {
  std::string out;
  for (char c : text) {
    if (!isspace(static_cast<unsigned char>(c))) out += c;
  }
  return out;
}

// Where the code names a member of `var`, as var.member: the index of the member's name
static std::vector<size_t> memberUses(const std::string &code, const std::string &var) {
  std::vector<size_t> uses;
  const std::string head = var + ".";
  size_t at = 0;
  while ((at = code.find(head, at)) != std::string::npos) {
    const size_t name = at + head.size();
    if ((at == 0 || (!isNameChar(code[at - 1]) && code[at - 1] != '.' && code[at - 1] != '>')) &&
        name < code.size() && isNameChar(code[name]) && !isdigit(static_cast<unsigned char>(code[name]))) {
      uses.push_back(name);
    }
    at = name;
  }
  return uses;
}

static std::string nameAt(const std::string &code, size_t at) {
  size_t end = at;
  while (end < code.size() && isNameChar(code[end])) ++end;
  return code.substr(at, end - at);
}

static std::set<std::string> membersOf(const std::string &code, const std::string &var) {
  std::set<std::string> members;
  for (size_t at : memberUses(code, var)) members.insert(nameAt(code, at));
  return members;
}

static int usesOf(const std::string &code, const std::string &var, const std::string &member) {
  int n = 0;
  for (size_t at : memberUses(code, var)) {
    if (nameAt(code, at) == member) ++n;
  }
  return n;
}

// True when the code uses `var` in a way this test does not read: through a pointer, or
// handed on whole to another function, which could then write or read fields out of sight
static bool usedOutOfSight(const std::string &code, const std::string &var, std::string &how) {
  size_t at = 0;
  while ((at = code.find(var, at)) != std::string::npos) {
    const size_t end = at + var.size();
    const bool whole = (at == 0 || !isNameChar(code[at - 1])) && (end >= code.size() || !isNameChar(code[end]));
    if (whole && (at == 0 || (code[at - 1] != '.' && code[at - 1] != '>'))) {
      size_t after = end;
      while (after < code.size() && (code[after] == ' ' || code[after] == '\t')) ++after;
      const char c = (after < code.size()) ? code[after] : '\0';
      size_t before = at;
      while (before > 0 && (code[before - 1] == ' ' || code[before - 1] == '\t')) --before;
      const char b = (before > 0) ? code[before - 1] : '\0';
      const bool declared = (b == '&' && c == '=');  // const Type &var = ...;
      if (c != '.' && !declared) {
        const size_t lineStart = code.rfind('\n', at);
        const size_t lineEnd = code.find('\n', at);
        how = code.substr(lineStart == std::string::npos ? 0 : lineStart + 1,
                          (lineEnd == std::string::npos ? code.size() : lineEnd) -
                              (lineStart == std::string::npos ? 0 : lineStart + 1));
        return true;
      }
    }
    at = end;
  }
  return false;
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

// ---------------------------------------------------------------------------------------
// One file: its save function against its hash
// ---------------------------------------------------------------------------------------

struct SavedFile {
  const char *what;          // for the messages
  const char *saveFunction;
  const char *hashFunction;
  const char *var;           // the record's name in both functions
  const char *declaration;   // how both functions get it, without spaces
  const char *skip;          // how both leave out a record that is not saved, without spaces
  const char *waitsFor;      // how long a reading of this file may wait
  std::set<std::string> readings;
  std::vector<KnownOrNot> knownOrNot;
};

// The code of the one definition of `name`. False (and a failed check) when there is not
// exactly one, or its end is not found.
static bool oneFunction(const std::string &sketch, const char *name, std::string &code) {
  const std::vector<size_t> at = definitionsOf(sketch, name);
  CHECK_MSG(at.size() == 1,
            "the sketch has %zu definitions of %s() that begin with \"static \" and end with \" %s() {\", and "
            "this test reads exactly one. If the function was renamed or its first line changed, change "
            "flash_save_fields_test.cpp with it.",
            at.size(), name, name);
  if (at.size() != 1) return false;
  const bool ended = codeOfBody(sketch, at[0], code);
  CHECK_MSG(ended, "the end of %s() was not found", name);
  return ended;
}

static void checkFile(const std::string &sketch, const SavedFile &file) {
  std::string saveCode, hashCode;
  if (!oneFunction(sketch, file.saveFunction, saveCode)) return;
  if (!oneFunction(sketch, file.hashFunction, hashCode)) return;
  const std::string var = file.var;

  // Both functions walk the same records under the same name, and leave out the same ones.
  // Then `var.field` means the same field in both, and a record that is not saved is not in
  // the hash either.
  const std::string saveSquashed = withoutSpaces(saveCode);
  const std::string hashSquashed = withoutSpaces(hashCode);
  bool sameRecords = true;
  for (const char *fn : {file.saveFunction, file.hashFunction}) {
    const std::string &squashed = (fn == file.saveFunction) ? saveSquashed : hashSquashed;
    const std::string &code = (fn == file.saveFunction) ? saveCode : hashCode;
    const bool declared = squashed.find(file.declaration) != std::string::npos;
    const bool skips = squashed.find(file.skip) != std::string::npos;
    CHECK_MSG(declared,
              "%s() no longer gets its record as `%s`. This test reads the fields of `%s` in it: change "
              "flash_save_fields_test.cpp with the function.",
              fn, file.declaration, file.var);
    CHECK_MSG(skips,
              "%s() no longer leaves out a record with `%s`. %s() and %s() have to leave out the same "
              "records.",
              fn, file.skip, file.saveFunction, file.hashFunction);
    std::string how;
    const bool outOfSight = usedOutOfSight(code, var, how);
    CHECK_MSG(!outOfSight,
              "%s() uses `%s` other than as %s.field, in the line: %s\nThis test reads only the fields that "
              "the function itself names. If another function now writes or reads some of them, teach "
              "flash_save_fields_test.cpp to read that one too.",
              fn, file.var, file.var, how.c_str());
    if (!declared || !skips || outOfSight) sameRecords = false;
  }
  if (!sameRecords) return;

  const std::set<std::string> saved = membersOf(saveCode, var);
  const std::set<std::string> hashed = membersOf(hashCode, var);
  CHECK_MSG(saved.count("clientUid") == 1 && hashed.count("clientUid") == 1,
            "%s() and %s() should both name %s.clientUid: was something else read than the two functions?",
            file.saveFunction, file.hashFunction, file.var);

  std::set<std::string> knownOrNot;
  for (const KnownOrNot &k : file.knownOrNot) knownOrNot.insert(k.field);

  // A saved field is in the hash, or it is a reading
  std::set<std::string> savedReadings;
  for (const std::string &field : saved) {
    const bool inHash = hashed.count(field) == 1;
    const bool reading = file.readings.count(field) == 1;
    if (reading) savedReadings.insert(field);
    CHECK_MSG(inHash || reading,
              "%s() saves %s.%s, which %s() does not read and which this test does not know as a reading.\n"
              "  As it stands, a change of that field alone is saved up to %s late, and a restart before\n"
              "  that takes it back.\n"
              "  - If a restart must not take a change of it back (a name, a setting, an alarm state, a\n"
              "    time that a decision goes by), let %s() read it.\n"
              "  - If the client's next report brings it again (a measured value, its time), name it as a\n"
              "    reading in tests/host/flash_save/flash_save_fields_test.cpp.",
              file.saveFunction, file.var, field.c_str(), file.hashFunction, file.waitsFor, file.hashFunction);
    CHECK_MSG(!(inHash && reading),
              "%s() reads %s.%s, and this test names that field as a reading. A reading in the hash makes "
              "every report a save that may not wait, which is the wear this hash is there to avoid. Take "
              "it out of the hash, or out of the readings in flash_save_fields_test.cpp if a restart must "
              "not take it back.",
              file.hashFunction, file.var, field.c_str());
  }

  // The hash reads nothing that is not saved
  for (const std::string &field : hashed) {
    CHECK_MSG(saved.count(field) == 1,
              "%s() reads %s.%s, which %s() does not save. A change of it would ask for a save that puts "
              "the same text on the chip. Save the field, or take it out of the hash.",
              file.hashFunction, file.var, field.c_str(), file.saveFunction);
  }

  // What is read as "known or not" is read so, once
  for (const KnownOrNot &k : file.knownOrNot) {
    const bool so = hashSquashed.find(k.readAs) != std::string::npos && usesOf(hashCode, var, k.field) == 1;
    CHECK_MSG(so,
              "%s() is to read %s.%s only as known or not, as `%s` and nowhere else: its value is a reading "
              "that every report changes.",
              file.hashFunction, file.var, k.field, k.readAs);
    CHECK_MSG(saved.count(k.field) == 1, "%s() no longer saves %s.%s", file.saveFunction, file.var, k.field);
  }

  // A reading named here that the sketch does not save (a field of a pull request that is not
  // merged yet, or one that is gone) is no fault. It is said, so that the list can be tidied.
  std::set<std::string> notSaved;
  for (const std::string &field : file.readings) {
    if (saved.count(field) == 0) notSaved.insert(field);
  }

  printf("%-22s %zu saved: %zu in the hash (%zu of them only as known or not), %zu readings\n", file.what,
         saved.size(), hashed.size(), knownOrNot.size(), savedReadings.size());
  if (!notSaved.empty()) {
    printf("%-22s named as readings here and not saved by this sketch: %s\n", "", listed(notSaved).c_str());
  }
}

int main(int argc, char **argv) {
  const char *path = (argc > 1) ? argv[1] : SERVER_SKETCH;
  std::string sketch;
  if (!readFile(path, sketch) || sketch.empty()) {
    fprintf(stderr, "cannot read the server sketch: %s\n", path);
    return 2;
  }

  SavedFile registry;
  registry.what = "sensor registry";
  registry.saveFunction = "saveSensorRegistry";
  registry.hashFunction = "sensorRegistryKeyHash";
  registry.var = "rec";
  registry.declaration = "constSensorRecord&rec=gSensorRecords[i];";
  registry.skip = "if(rec.clientUid[0]=='')continue;";
  registry.waitsFor = "an hour";
  registry.readings = setOf(kRegistryReadings);

  SavedFile metadata;
  metadata.what = "client metadata";
  metadata.saveFunction = "saveClientMetadataCache";
  metadata.hashFunction = "clientMetadataKeyHash";
  metadata.var = "meta";
  metadata.declaration = "constClientMetadata&meta=gClientMetadata[i];";
  metadata.skip = "if(meta.clientUid[0]=='')continue;";
  metadata.waitsFor = "six hours";
  metadata.readings = setOf(kMetadataReadings);
  for (const KnownOrNot &k : kMetadataKnownOrNot) metadata.knownOrNot.push_back(k);

  checkFile(sketch, registry);
  checkFile(sketch, metadata);

  printf("%-22s %s\n", "the saved fields", gFailures == 0 ? "ok" : "FAILED");
  printf("%ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
