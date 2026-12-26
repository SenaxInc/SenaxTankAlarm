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
//  - a hash reads no field that is not saved, and none that is saved only in whole seconds:
//    of such a field the file holds less than the value that the hash reads;
//  - no field is named below as a reading and read by the hash as well;
//  - the two fields that a hash reads only as "known or not" (a client's supply voltage and
//    its signal bars) are read that way and no other, by the question that decides their
//    write.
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
//  - in a hash: `h.text(rec.field);`, `h.number(rec.field);`, `h.flag(rec.field);` and, for a
//    field named below as known or not, `h.flag(<the question whether it is set>);`. Only
//    these make a field one that the hash reads;
//  - in a save function: `JsonObject obj = arr.add<JsonObject>();`, then writes,
//    `obj["key"] = <value>;`, and `if (<condition>)`, with or without `else`, around writes.
//
// A field counts as saved only when its value reaches the file whenever it is set, so the
// writes are read as closely, and what is known of a field is known of that field alone:
//  - a write's value is `rec.field` (the field as it is) or one constant alone, and
//    `(uint32_t)rec.field` for the times that are named below as saved in whole seconds, and
//    for those always. Anything else can name a field and write something else: a call, a
//    sum, a comparison, `sizeof`, a comma, and the cast for a level of 12.7;
//  - a key is spelled plainly, without a backslash, and written once: "\x6e" and "n" are one
//    key to the compiler, and the later write takes the earlier one's place in the file;
//  - a condition asks whether fields of the record are set, each in the one way that is
//    named below for that field, with what the field holds while it is not set: a text by
//    `rec.field[0] != '\0'`, a client's place by `!= 0.0f`, its signal by `>= 0`. One such
//    question, or several with `||` between them. A question that is right for one field
//    leaves out values of another: `> 0.0f` every place west of Greenwich, `> 0` a report of
//    zero bars;
//  - under a condition, a field's write is known when the condition asks whether that field
//    itself is set (what is not set needs no write), or for the fields that are named below
//    as what it is saved with, and not after an `else`. So the alarm state's write fails
//    under `if (rec.sensorMa > 0.0f)`, where it would be left out while no reading is known;
//  - where a field is saved with several others, the condition asks for each of them. A
//    client's place is known while its latitude or its longitude is not 0, so the place's
//    time is saved with both: under `if (meta.latitude != 0.0f)` alone it would be left out
//    for a place on the equator. And one condition around such a write asks for just the
//    fields that are named. Where each asks for more, the sketch and the list below do not
//    say the same of the field: with a list that names too little, a condition that later
//    left the unnamed field out would pass;
//  - a field that only a condition names is saved when the condition is that field alone,
//    `if (rec.field)`, and a write is done whenever it holds, under no further condition and
//    not after its `else`: a flag, which that write tells of.
// What such a form keeps of a field depends on the kind of member it is, and the test takes
// that from the record's struct:
//  - of a flag only "set or not" reaches the hash or the file, so `h.flag(rec.field);` and a
//    condition alone count only for a member that is one `bool`;
//  - `h.number(rec.field);` reads the bytes of the member itself, so it counts only for a
//    member that holds its value there: a number, a `bool`, a `char` or an array of these,
//    and not a pointer or a `String`. And not for a text (`char name[N]`): of a text the file
//    keeps what stands before its first zero byte, and h.number() reads the bytes after it
//    as well, which can change the hash, and bring a save, while the file stays as it is;
//  - `h.text(rec.field);` reads bytes up to the first zero byte, so it counts only for a
//    text;
//  - `obj["key"] = rec.field;` holds the value of one number, of one `bool` and of a text
//    (`char name[N]`). An array of bytes would be written as a text, up to its first zero
//    byte, and `(uint32_t)` of an array is its address.
// The struct is read for this alone, and a member of such a type only in its plain
// declarations: `float name;`, several names with commas between them, an array and a first
// value that is one constant. In a longer first value one compiler ends the declaration at a
// comma where another reads on, and a name after it would be taken for a member.
// The name of a type has to mean in the struct what it means everywhere, so the struct may
// not declare a type: no `using`, `typedef`, `struct`, `class`, `union`, `enum` or `typename`
// in it. After `using int32_t = char[24];` in the struct, `int32_t name;` is a text there.
// The same holds for the four functions: after `using uint32_t = double;` in a save
// function, `(uint32_t)rec.field` keeps every digit.
// Anything else in such a loop fails the test, and so does the record's name other than as
// rec.field in that loop, the records' array in any other place than the line that gets the
// record, and the loop's index after that line: the test may not pass because it sees less
// than is there. Whoever gives a function another shape teaches the test that shape. The
// test's own cases, at the end of this file, hold the reading itself to that: a small model
// of the two functions, and changes to it that have to fail, or to pass.
//
// Where the four functions and the two structs are found. Each is looked for by its first
// line, `static <type> <name>() {` or `struct <Record> {`, and read only where the compiler
// takes that line as it stands: in what is code (no comment, no text, no macro of several
// lines), at the top level of the sketch, outside of every `#if` block and after code that
// ends a declaration, with its closing brace outside of every `#if` block as well. And with
// no `#if` block in it whose parts each open or close a brace: the test counts the braces of
// every part and the compiler those of one, so the test could take an earlier brace for the
// definition's last and leave what follows unread. There has to be exactly one such line.
// So an old copy of a function that is kept in a comment or under `#if 0`, beside the one
// in use, is not read in the other's place: where the one in use is written in a way that
// this test does not find, the test fails. For that the whole sketch is read for what is
// code ("Reading the sketch: which of its text is code" below), up to the first thing that
// a compiler can read another way than this test would: a backslash at a line's end, a
// trigraph, the name of a file to include that is not plain, and the like. A definition is
// looked for only before that place.
//
// What it does not see: a function that the four call, another function that writes the same
// file, what a macro makes of the sketch's text (one that holds a brace, that takes a
// definition as its argument or that gives one of a definition's words another meaning),
// what a file that the sketch includes holds, and what a save function does outside its
// loop, preprocessor lines there included (there it only may not name the record or the
// records' array, and not declare a type): the loop stands in a `#if` block of its function
// today, and whether the build takes that block this test does not ask. It does not read
// the loaders either: whether a restart reads back what was saved is not its question, nor
// whether a field that was left unwritten because it was not set comes back as not set.
// What a field holds while it is not set is said below by a person, as the readings are:
// the test holds each condition to that, and cannot tell whether it was said rightly. What
// a field is saved with is said by a person too: the test holds that list and the sketch's
// conditions to each other, and cannot tell when both are wrong in the same way. And it
// does not ask how ArduinoJson spells a number: a `double` is written with nine decimal
// places at most, and with six when a `float` holds its value exactly.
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
                         // wait all the same: sensorRegistryBehind() looks at this field and at
                         // alarmSeenEpoch (sensorHeardEpoch()).
  "readingEpoch",        // when the level was measured, where its note says so. A report
                         // brings it with the level it belongs to.
  "dailyTimePending",    // whether lastUpdateEpoch is a report's time still, and no reading's
  "nameEpoch",           // when the note was passed on that last told the site and the label (which
                         // are in the hash). The next note tells them again.
  "userNumberEpoch",     // the same for the Display Number
  "alarmSeenEpoch",      // when a daily report last listed the sensor's alarm. The next one does so
                         // again, and three days may go by before the record is in question. After a
                         // long silence it does not wait either.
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
  "weather",             // what was forecast there: the next forecast, within hours, brings it again
  "locationAskedEpoch",  // when the client was last asked for its place: a day's wait, at the most
                         // asked once more after a restart
};

// What a hash reads only as "known or not". The value is a reading, but whether there is one
// at all must be right after a restart. The hash has to read such a field as
// `h.flag(<the question whether it is set>);`, once, with the question that is named for
// the field below: the one that decides its write as well.
static const char *const kMetadataKnownOrNot[] = {"vinVoltage", "signalBars"};

// Fields that are saved only together with something else. Their writes stand under a
// condition that asks whether that is set, and not whether they are themselves: a time's
// value, a count since that time, the parts of one report mean something only then. Under
// any other condition a field that the test counts as saved could stay unwritten while it
// is set, so each such field is named with what it is saved with: one field, or several
// where the thing they make up is known while any one of them is set. A client's place is
// known while its latitude or its longitude is not 0, so the place's time is saved with
// both: under a condition that asks for the latitude alone, the time of a place on the
// equator would be left out.
// The sketch and this list have to say the same. A condition around such a write asks for
// every field that is named here, and one of the conditions for just these. Where the
// sketch's condition asks for more, a list that names too little would go unnoticed, and
// with it a later condition that leaves the unnamed field out.
struct SavedWith {
  const char *field;
  std::vector<const char *> with;
};
static const SavedWith kRegistrySavedWith[] = {
  {"smsAlertsInLastHour", {"lastSmsAlertEpoch"}},     // the SMS count of the hour that began then
};
static const SavedWith kMetadataSavedWith[] = {
  {"vinVoltageEpoch", {"vinVoltage"}},                // the supply voltage's time
  {"locationEpoch", {"latitude", "longitude"}},       // since when the client is at its place
  {"nwsGridOffice", {"nwsGridValid"}},                // the weather grid's parts
  {"nwsGridX", {"nwsGridValid"}},
  {"nwsGridY", {"nwsGridValid"}},
  {"otaStateEpoch", {"otaState"}},                    // an update's state: its time, detail and tries
  {"otaDetail", {"otaState"}},
  {"otaAttempts", {"otaState"}},
  {"signalRssi", {"signalBars"}},                     // one signal report
  {"signalRsrp", {"signalBars"}},
  {"signalRsrq", {"signalBars"}},
  {"signalRat", {"signalBars"}},
  {"lastSystemAlarmEpoch", {"lastSystemAlarmType"}},  // the last system alarm's time
};

// How a condition around a write asks whether a field is set: for each field one question
// and no other. `test` is what follows `rec.field` in it, as joined() below writes it, and
// `unset` says what the field holds while it is not set, for the message. A value that the
// question leaves out is not written, and comes back from the file as what the loader puts
// there, so the question may leave out that one value alone: a place is saved by `!= 0.0f`
// because a longitude west of Greenwich is below zero, and a signal by `>= 0` because zero
// bars is a report. Whoever puts a new field's write under a condition names the field here.
struct SetTest {
  const char *field;
  const char *test;
  const char *unset;
};
static const SetTest kRegistrySetTests[] = {
  {"userNumber", ">0", "0: no number was given"},
  {"contents", "[0]!='\\0'", "an empty text"},
  {"objectType", "[0]!='\\0'", "an empty text"},
  {"sensorType", "[0]!='\\0'", "an empty text"},
  {"measurementUnit", "[0]!='\\0'", "an empty text"},
  {"sensorMa", ">0.0f", "0: the report had no such reading, and a reading is above zero"},
  {"sensorVoltage", ">0.0f", "0: the report had no such reading, and a reading is above zero"},
  {"alarmType", "[0]!='\\0'", "an empty text"},
  {"firstSeenEpoch", ">0.0", "0: no time"},
  {"lastSmsAlertEpoch", ">0.0", "0: no SMS was sent"},
  {"reminderSnoozeEpoch", ">0.0", "0: not snoozed"},
  {"readingEpoch", ">0.0", "0: no note said when the level was measured"},
  {"dailyTimePending", "", "false"},
  {"nameEpoch", ">0", "0: no note has told the site and the label"},
  {"userNumberEpoch", ">0", "0: no note has told the number"},
  {"alarmSeenEpoch", ">0.0", "0: no daily report has listed an alarm of the sensor"},
};
static const SetTest kMetadataSetTests[] = {
  {"vinVoltage", ">0.0f", "0: no supply voltage was reported, and a voltage is above zero"},
  {"latitude", "!=0.0f", "0, and the longitude too: no place is known. South of the equator it is below zero"},
  {"longitude", "!=0.0f", "0, and the latitude too: no place is known. West of Greenwich it is below zero"},
  {"nwsGridValid", "", "false"},
  {"firmwareVersion", "[0]!='\\0'", "an empty text"},
  {"expectedFirmwareVersion", "[0]!='\\0'", "an empty text"},
  {"otaState", "[0]!='\\0'", "an empty text"},
  {"otaDetail", "[0]!='\\0'", "an empty text"},
  {"otaAttempts", ">0", "0: no try failed"},
  {"signalBars", ">=0", "-1: no report of a weak signal. An older server also kept 0 to 4 bars"},
  {"signalRat", "[0]!='\\0'", "an empty text"},
  {"signalEpoch", ">0.0", "0: no daily report has said anything of the signal"},
  {"lastSystemAlarmType", "[0]!='\\0'", "an empty text"},
  {"weather", "[0]!='\\0'", "an empty text"},
  {"locationAskedEpoch", ">0.0", "0: the client was not asked for its place"},
  {"staleAlertSent", "", "false"},
  {"staleDeletionPending", "", "false"},
};

// The times that are saved in whole seconds, as `(uint32_t)rec.field`. Written as it is, a
// `double` that a `float` holds exactly gets seven digits from ArduinoJson, and a whole time
// comes back minutes off. The cast is for these alone: of any other field it would drop a
// part of the value (and none of these may be read by a hash).
static const char *const kRegistryInSeconds[] = {"lastUpdateEpoch", "readingEpoch", "alarmSeenEpoch"};
static const char *const kMetadataInSeconds[] = {"locationEpoch", "locationAskedEpoch", "signalEpoch",
                                                  "vinVoltageEpoch"};

// One saved file: its two functions, how both walk the records, and what this test knows
// of its fields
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
  std::set<std::string> knownOrNot;              // what the hash reads only as known or not
  std::map<std::string, std::set<std::string>> savedWith;  // a field, and what it is saved with
  std::map<std::string, SetTest> setTests;       // a field, and how it is asked whether it is set
  std::set<std::string> inSeconds;               // the times that are saved in whole seconds
};

// Puts what this test knows of a file's fields into `file`: the lists above, or the model's
template <size_t R, size_t W, size_t T, size_t S>
static void knownFields(SavedFile &file, const char *const (&readings)[R], const SavedWith (&savedWith)[W],
                        const SetTest (&setTests)[T], const char *const (&inSeconds)[S]) {
  file.readings = std::set<std::string>(readings, readings + R);
  for (const SavedWith &named : savedWith) {
    check(file.savedWith.count(named.field) == 0, "flash_save_fields_test.cpp names twice what %s.%s is saved with",
          file.var, named.field);
    // With nothing named, every condition would ask for all of it
    check(!named.with.empty(), "flash_save_fields_test.cpp names nothing that %s.%s is saved with", file.var, named.field);
    file.savedWith[named.field] = std::set<std::string>(named.with.begin(), named.with.end());
  }
  for (const SetTest &test : setTests) {
    check(file.setTests.count(test.field) == 0, "flash_save_fields_test.cpp names two questions for whether %s.%s is set",
          file.var, test.field);
    file.setTests[test.field] = test;
  }
  file.inSeconds = std::set<std::string>(inSeconds, inSeconds + S);
}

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

// The line of `text` that the character at `at` is in, counted from 1
static int lineAt(const std::string &text, size_t at) {
  int line = 1;
  for (size_t i = 0; i < at && i < text.size(); ++i) {
    if (text[i] == '\n') ++line;
  }
  return line;
}

// ---------------------------------------------------------------------------------------
// Reading the sketch: which of its text is code, and where a definition stands
// ---------------------------------------------------------------------------------------

// A line `static void saveSensorRegistry() {` can stand in a comment, in a text or in a part
// of the sketch that the compiler leaves out, beside the definition that the compiler takes
// and that this test does not find, because its first line is written another way. Read in
// its place, such a copy would let a new field of the real one pass unseen. So a definition
// is looked for only in what is code, and it has to stand where the compiler takes it as it
// is. For that the sketch is read from its first character on:
//  - a comment, and what stands between the quotes of a string, of a character literal or of
//    a raw string, is no code. In `text` below all of that is blank, at the same places;
//  - a line whose first sign is `#` is a preprocessor line (`##` is another sign, and begins
//    none). A brace in it opens nothing, and `#if`, `#ifdef`, `#ifndef` and `#endif` say what
//    stands inside a `#if` block. Where it goes on in the next line, as a macro of several
//    lines does, those lines are no code either;
//  - the braces of the code say what stands inside a struct, a namespace or a function.
// Some things are read as the compilers of the sketch's build and of this test read them
// (GCC and clang, asked for each): a string or a character literal that does not end on its
// line ends with the line, in a part that the preprocessor leaves out without a word; a
// number goes on through letters, through the sign of an exponent and through a `'` between
// its digits, so `0R"(` begins no raw string and `1'000` no character literal.
//
// The reading ends at the first thing that a compiler can read another way than this test
// would (`read` is that place, `why` what stands there). A definition is looked for in what
// stands before that place, and what the test read there of a comment or of a literal is
// blank like the rest. From there on it cannot tell what is code:
//  - a NUL character, and a carriage return without a line feed (it ends a line, and a
//    comment with it);
//  - a backslash at the end of a line (the compiler joins the two lines before it looks for
//    the end of a comment or of a literal, also where another backslash stands before it),
//    other than in a raw string, in a block comment, where only `*`, the backslash and `/` in
//    the next line would end the comment early, and at the end of a preprocessor line that
//    goes on plainly: a blank before the backslash, the line feed right after it, and the
//    line's name before it (`#` and `if` may not be two lines apart);
//  - `??=`, `??/`, `??'`, `??<` and `??>`, which a compiler that is held to the standard
//    before C++17 reads as `#`, a backslash, `^` (and no quote) and braces, in a comment only
//    `??/`; and `<%`, `%>` and `%:`, which every compiler reads as braces and `#`;
//  - a comment or a raw string that does not end, and a raw string that has more between its
//    quote and its parenthesis than letters, digits and `_`, 16 at most;
//  - a raw string right after the second quote of another literal, `"a"R"(b)"`: there a
//    compiler takes a name for the first literal's suffix, or it does not, by what the name
//    is and what macros there are (GCC and clang do not read this one alike);
//  - in the code a backslash, a `$`, a character that is not ASCII (each could be part of a
//    name, and `xR"(` begins no raw string where `R"(` does), and a `#` that begins its line
//    after a comment that began in an earlier line, behind code: it begins no preprocessor
//    line;
//  - in a preprocessor line, a comment or a raw string that goes on in the next line;
//  - the name of a file to include, in a `#include` line or after `__has_include`, that is
//    not plain: see fileNameEnds(). And `__has_include` outside of a preprocessor line;
//  - a `'` in a number or right after one where an older GCC, a later GCC and clang do not
//    end the number at the same place: see quoteNotReadAlike();
//  - a closing brace with no brace open, and `#else`, `#elif` or `#endif` with no `#if` open;
//  - a `#if` block whose parts do not all leave the same number of braces open, or that has
//    no `#else` and does not close just the braces it opens: after it, what stands inside
//    braces would depend on what the preprocessor takes.
// What a macro makes of the text is not read: see the limits at the top of this file.
struct Code {
  std::string text;  // the sketch, blank where it is a comment or what a literal holds
  size_t read = 0;   // how far it was read: up to the first thing that this test does not read
  std::string why;   // what stands there, with its line. Empty when it was read to its end
};

// Where the number that begins at `i` ends, as the preprocessor of the sketch's build reads
// one: with the letters that follow its digits (`0R"(` begins no raw string), an exponent's
// sign and the ' between digits, which is then not the beginning of a character literal
static size_t numberEnds(const std::string &text, size_t i) {
  size_t j = i + 1;
  while (j < text.size()) {
    const char d = text[j];
    const bool exponentSign = (d == '+' || d == '-') && strchr("eEpP", text[j - 1]) != nullptr;
    const bool separator = d == '\'' && j + 1 < text.size() && isNameChar(text[j + 1]);
    if (!isNameChar(d) && d != '.' && !exponentSign && !separator) break;
    ++j;
  }
  return j;
}

// A `'` in the number at [begin, end), or right after it, that the compilers do not read
// alike: before a `.` or a second `'` (GCC goes on with the number there, at the point only
// an older GCC, and clang does not), and before `e+` or the like (an older GCC takes the sign
// for the number's, a later GCC and clang do not). The older GCC that was asked is g++ 9, the
// nearest at hand to the GCC 7 of the Opta's build. Its place, or std::string::npos.
static size_t quoteNotReadAlike(const std::string &text, size_t begin, size_t end) {
  for (size_t k = begin; k + 2 < end; ++k) {
    const bool exponent = text[k + 1] == 'e' || text[k + 1] == 'E' || text[k + 1] == 'p' || text[k + 1] == 'P';
    if (text[k] == '\'' && exponent && (text[k + 2] == '+' || text[k + 2] == '-')) return k;
  }
  if (end + 1 < text.size() && text[end] == '\'' && (text[end + 1] == '.' || text[end + 1] == '\'')) return end;
  return std::string::npos;
}

// A backslash at `i` that ends its line: nothing but blanks between it and the line feed
static bool endsItsLine(const std::string &text, size_t i) {
  size_t j = i + 1;
  while (j < text.size() && isBlank(text[j])) ++j;
  return j == text.size() || text[j] == '\n';
}

// A trigraph at `i` that changes what is code: in a comment only the one for a backslash
static bool isTrigraph(const std::string &text, size_t i, bool inComment) {
  if (i + 2 >= text.size() || text[i] != '?' || text[i + 1] != '?') return false;
  const char third = text[i + 2];
  return third == '/' || (!inComment && (third == '=' || third == '\'' || third == '<' || third == '>'));
}

// Where the name of a file ends that begins at `i`, as `#include` and `__has_include()` take
// one, when it is plain: `<name>` or `"name"`, the name of letters, digits, `_`, `.`, `+`, `-`
// and single `/`. 0 when it is not. A compiler reads such a name by rules of its own (a quote,
// `//` and `/*` begin nothing between `<` and `>`, and a backslash is no escape between the
// quotes), and not every compiler by the same: a plain one reads the same by all of them.
static size_t fileNameEnds(const std::string &text, size_t i) {
  if (i >= text.size() || (text[i] != '<' && text[i] != '"')) return 0;
  const char closes = (text[i] == '<') ? '>' : '"';
  size_t j = i + 1;
  while (j < text.size() && text[j] != '\0' && (isNameChar(text[j]) || strchr("./+-", text[j]) != nullptr) &&
         !(text[j] == '/' && text[j - 1] == '/')) {
    ++j;
  }
  return (j > i + 1 && j < text.size() && text[j] == closes) ? j + 1 : 0;
}

// Makes blank in `text`, a copy of the sketch, what is no code. False at the first thing
// that is not read (see above), with its place and what it is.
static bool blankWhatIsNoCode(const std::string &sketch, std::string &text, size_t &at, const char *&why) {
  static const char *const kRawStrings[] = {"R", "LR", "uR", "UR", "u8R"};
  static const char kTrigraph[] = "a trigraph (`??` and a third character, which a compiler may read as one other character)";
  static const char kGoesOn[] = "a line that goes on in the next one, with a backslash at its end";
  static const char kLineGoesOn[] = "a preprocessor line that goes on in the next one, with a comment or a raw string";
  static const char kSuffix[] = "a raw string right after the closing quote of another literal (a compiler can take its `R` "
                                "for the end of the first one, and then it is no raw string)";
  static const char kFileName[] = "the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, "
                                  "`.`, `+`, `-` and single `/` (a compiler reads such a name by rules of its own)";
  static const char kFileLine[] = "a `#include` line with more in it than the file's name and a comment";
  static const char kQuoteInNumber[] = "a `'` in or after a number that compilers do not read alike (before a `.`, before a "
                                       "second `'` or before the sign of an exponent)";
  static const char kFileAsked[] = "`__has_include` or the like outside of a preprocessor line (a compiler takes what follows "
                                   "it for a file's name, also in the next line)";
  const size_t size = sketch.size();
  bool lineBegins = true;     // only blanks and comments on this line so far
  bool inDirective = false;   // in a preprocessor line
  size_t directiveAt = 0;     // where its `#` is
  size_t goesOnFrom = size;   // where the further lines of a preprocessor line begin
  bool fileNamed = false;     // in a `#include` line, after the file's name
  const auto blank = [&text](size_t from, size_t to) {
    for (size_t k = from; k < to; ++k) {
      if (text[k] != '\n') text[k] = ' ';
    }
  };
  // The reading ends at `where`. What it read of a comment or of a literal up to there, from
  // `from` on, is no code, and neither are the further lines of a preprocessor line: a
  // definition is looked for in everything before `where`.
  const auto refuse = [&](size_t where, const char *what, size_t from = std::string::npos) {
    if (from < where) blank(from, where);
    if (goesOnFrom < where) blank(goesOnFrom, where);
    at = where;
    why = what;
    return false;
  };
  size_t i = 0;
  while (i < size) {
    const char c = sketch[i];
    const char next = (i + 1 < size) ? sketch[i + 1] : '\0';
    if (c == '\n') {
      blank(goesOnFrom, i);  // the further lines of a preprocessor line are no code of their own
      goesOnFrom = size;
      lineBegins = true;
      inDirective = false;
      fileNamed = false;
      ++i;
      continue;
    }
    if (isBlank(c)) {
      ++i;
      continue;
    }
    if (c == '/' && next == '/') {
      size_t end = sketch.find('\n', i);
      if (end == std::string::npos) end = size;
      for (size_t k = i; k < end; ++k) {
        if (sketch[k] == '\\' && endsItsLine(sketch, k)) {
          return refuse(k, "a comment that goes on in the next line, with a backslash at its end", i);
        }
        if (isTrigraph(sketch, k, true)) return refuse(k, kTrigraph, i);
      }
      blank(i, end);
      i = end;
      continue;
    }
    if (c == '/' && next == '*') {
      const size_t end = sketch.find("*/", i + 2);
      if (end == std::string::npos) return refuse(i, "a comment that does not end");
      for (size_t k = i + 2; k < end; ++k) {
        if (sketch[k] == '\\' && sketch[k - 1] == '*' && endsItsLine(sketch, k)) {
          return refuse(k, "a comment with `*` and a backslash at the end of a line", i);
        }
        if (isTrigraph(sketch, k, true)) return refuse(k, kTrigraph, i);
        if (sketch[k] == '\n' && inDirective) return refuse(i, kLineGoesOn);
      }
      blank(i, end + 2);
      i = end + 2;
      continue;
    }
    if (fileNamed) return refuse(i, kFileLine);
    if (c == '"' || c == '\'') {
      // To its second quote, or to the end of its line: a compiler ends it there as well, in
      // a part that the preprocessor leaves out without a word
      size_t j = i + 1;
      bool goesOn = false;
      while (j < size && sketch[j] != c && sketch[j] != '\n' && !goesOn) {
        // The lines are joined first: a backslash at the line's end is no part of the
        // literal, also where another backslash stands before it
        if (sketch[j] == '\\' && sketch[j + 1] == '\\' && endsItsLine(sketch, j + 1)) ++j;
        if (sketch[j] == '\\' && endsItsLine(sketch, j)) {
          goesOn = true;
        } else {
          j += (sketch[j] == '\\') ? 2 : 1;  // the character after a backslash ends nothing
        }
      }
      for (size_t k = i; k < j; ++k) {
        if (isTrigraph(sketch, k, false)) return refuse(k, kTrigraph, i + 1);
      }
      if (goesOn) return refuse(j, kGoesOn, i + 1);
      blank(i + 1, j);
      i = (j < size && sketch[j] == c) ? j + 1 : j;
      lineBegins = false;
      continue;
    }
    if (isdigit(static_cast<unsigned char>(c)) != 0 || (c == '.' && isdigit(static_cast<unsigned char>(next)) != 0)) {
      const size_t end = numberEnds(sketch, i);
      const size_t quote = quoteNotReadAlike(sketch, i, end);
      if (quote != std::string::npos) return refuse(quote, kQuoteInNumber);
      i = end;
      lineBegins = false;
      continue;
    }
    if (isNameChar(c)) {
      size_t j = i + 1;
      while (j < size && isNameChar(sketch[j])) ++j;
      {
        // `#include` and `__has_include()` name a file, and a compiler reads that name by
        // rules of its own: see fileNameEnds(). In a `#include` line it reads the whole line
        // so, and after `__has_include` the next word, or the one after a parenthesis.
        const std::string name = sketch.substr(i, j - i);
        bool first = inDirective;  // the line's own name: nothing but blanks between its `#` and it
        for (size_t k = directiveAt + 1; first && k < i; ++k) {
          if (!isBlank(text[k])) first = false;
        }
        const bool includes = first && (name == "include" || name == "include_next" || name == "import" || name == "embed");
        const bool asks = name == "__has_include" || name == "__has_include_next" || name == "__has_embed";
        if (asks && !inDirective) return refuse(i, kFileAsked);
        size_t k = j;
        while (k < size && isBlank(sketch[k])) ++k;
        if (asks && k < size && sketch[k] == '(') {
          ++k;
          while (k < size && isBlank(sketch[k])) ++k;
        }
        const char begins = (k < size) ? sketch[k] : '\n';
        size_t word = k;  // a name there with a quote right after it is a literal as well
        while (word < size && isNameChar(sketch[word])) ++word;
        const bool quoted = begins == '\'' || (word > k && word < size && (sketch[word] == '"' || sketch[word] == '\''));
        const bool comment = begins == '/' && k + 1 < size && (sketch[k + 1] == '/' || sketch[k + 1] == '*');
        if (includes || (asks && (begins == '<' || begins == '"' || begins == '\\' || quoted || comment))) {
          const size_t end = fileNameEnds(sketch, k);
          if (end == 0) return refuse(i, kFileName);
          fileNamed = includes;
          lineBegins = false;
          i = end;
          continue;
        }
      }
      bool raw = false;
      for (const char *prefix : kRawStrings) {
        if (j < size && sketch[j] == '"' && sketch.compare(i, j - i, prefix) == 0) raw = true;
      }
      lineBegins = false;
      if (!raw) {
        i = j;
        continue;
      }
      // Right after a literal's second quote a compiler takes a name for the literal's own
      // suffix (`"a"R` and then `"(b)"`, an ordinary string), or it does not, by what the name
      // is and what macros there are
      if (i > 0 && (sketch[i - 1] == '"' || sketch[i - 1] == '\'')) return refuse(i, kSuffix);
      // R"delimiter( ... )delimiter": nothing ends it but that last part, a quote does not
      size_t open = j + 1;
      while (open < size && open - j <= 16 && isNameChar(sketch[open])) ++open;
      if (open >= size || sketch[open] != '(') {
        return refuse(i, "a raw string that has more between its quote and its parenthesis than letters, digits and `_`, "
                         "16 at most");
      }
      const std::string closes = ")" + sketch.substr(j + 1, open - (j + 1)) + "\"";
      const size_t end = sketch.find(closes, open + 1);
      if (end == std::string::npos) return refuse(i, "a raw string that does not end");
      if (inDirective && sketch.find('\n', open) < end) return refuse(i, kLineGoesOn);
      blank(j + 1, end + closes.size() - 1);
      i = end + closes.size();
      continue;
    }
    if (isTrigraph(sketch, i, false)) return refuse(i, kTrigraph);
    if ((c == '<' && next == '%') || (c == '%' && (next == '>' || next == ':'))) {
      return refuse(i, "a digraph (`<%`, `%>` or `%:`, which a compiler reads as a brace or as `#`)");
    }
    if (c == '\\' && endsItsLine(sketch, i)) {
      // A preprocessor line may go on (a macro of several lines). It is read where a blank
      // stands before the backslash and the line feed right after it, so that nothing is
      // joined across the two lines, and where the line's name stands before it: `#` and
      // `if` may not be two lines apart.
      const size_t lineFeed = (next == '\r') ? i + 2 : i + 1;
      const bool plain = lineFeed < size && sketch[lineFeed] == '\n' && i > 0 && isBlank(sketch[i - 1]);
      bool named = false;
      for (size_t k = directiveAt + 1; k < i; ++k) {
        if (!isBlank(text[k])) named = true;
      }
      if (!inDirective || !named || !plain) return refuse(i, kGoesOn);
      text[i] = ' ';
      if (goesOnFrom == size) goesOnFrom = lineFeed + 1;
      i = lineFeed + 1;
      continue;
    }
    if (c == '\\' || c == '$' || c == '@' || c == '`' || static_cast<unsigned char>(c) >= 0x7f ||
        static_cast<unsigned char>(c) < 0x20) {
      return refuse(i, "a character outside of comments and literals that this test does not read");
    }
    if (c == '#' && next == '#') {
      // `##` is one sign to the compiler wherever it stands, and it begins no preprocessor line
      lineBegins = false;
      i += 2;
      continue;
    }
    if (c == '#' && lineBegins) {
      inDirective = true;
      directiveAt = i;
    } else if (c == '#' && !inDirective) {
      // Behind code it is no preprocessor line, whatever stands before it on its own line:
      // a comment that began in an earlier line does. openAt() goes by the line.
      size_t k = i;
      while (k > 0 && text[k - 1] != '\n' && isBlank(text[k - 1])) --k;
      if (k == 0 || text[k - 1] == '\n') {
        return refuse(i, "a `#` that begins its line and no preprocessor line, after a comment that began behind code");
      }
    }
    lineBegins = false;
    ++i;
  }
  blank(goesOnFrom, size);
  return true;
}

// What stands open at a place of the code: the braces and the `#if` blocks, each with the
// line that opens it, and what the last code before the place was
struct Open {
  struct If {
    int line = 0;
    std::vector<int> braces;  // the braces that were open at its `#if`
    bool hasPart = false;     // a part of it has ended
    size_t partLeaves = 0;    // and left so many braces open
    bool hasElse = false;
  };
  std::vector<int> braces;
  std::vector<If> ifs;
  char last = '\0';  // the last character of code that is not in a preprocessor line ('\0': none)
  int lastLine = 0;
  int choiceInDeclaration = 0;  // the line of `#if`, `#else`, `#endif` or the like that stands in the middle
                                // of a declaration, since the last code outside of every `#if` block (0: none)
};

// Follows the braces and the `#if` blocks of `text`, which is code as blankWhatIsNoCode()
// leaves it, from its beginning up to `to`. False at the first thing that is not read (see
// above), with its place and what it is.
static bool openAt(const std::string &text, size_t to, Open &open, size_t &at, std::string &why) {
  open = Open();
  const auto refuse = [&at, &why](size_t where, const std::string &what) {
    at = where;
    why = what;
    return false;
  };
  int line = 0;
  size_t lineStart = 0;
  while (lineStart < to && lineStart < text.size()) {
    ++line;
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    const size_t stop = (lineEnd < to) ? lineEnd : to;
    size_t first = lineStart;
    while (first < stop && isBlank(text[first])) ++first;
    if (first < stop && text[first] == '#' && !(first + 1 < text.size() && text[first + 1] == '#')) {
      size_t nameBegin = first + 1;
      while (nameBegin < stop && isBlank(text[nameBegin])) ++nameBegin;
      size_t nameEnd = nameBegin;
      while (nameEnd < stop && isNameChar(text[nameEnd])) ++nameEnd;
      const std::string name = text.substr(nameBegin, nameEnd - nameBegin);
      const bool opens = name == "if" || name == "ifdef" || name == "ifndef";
      const bool closes = name == "endif";
      const bool nextPart = name == "elif" || name == "else" || name == "elifdef" || name == "elifndef";
      if (opens || closes || nextPart) {
        // Where the preprocessor chooses in the middle of a declaration, it chooses what the
        // next line of code is part of
        const bool declarationEnded = open.last == '\0' || open.last == ';' || open.last == '}';
        if (!declarationEnded && open.choiceInDeclaration == 0) open.choiceInDeclaration = line;
      }
      if (opens) {
        Open::If block;
        block.line = line;
        block.braces = open.braces;
        open.ifs.push_back(block);
      } else if (closes || nextPart) {
        if (open.ifs.empty()) return refuse(first, "`#" + name + "` with no `#if` open");
        // Whatever part the preprocessor takes, and when it takes none, the same number of
        // braces has to be open after the block
        Open::If &block = open.ifs.back();
        const std::string ofLine = "the `#if` block of line " + std::to_string(block.line);
        if (block.hasPart && block.partLeaves != open.braces.size()) {
          return refuse(first, "a part of " + ofLine + " that leaves more or fewer braces open than the part before it");
        }
        block.hasPart = true;
        block.partLeaves = open.braces.size();
        if (name == "else") block.hasElse = true;
        if (closes) {
          if (!block.hasElse && block.partLeaves != block.braces.size()) {
            return refuse(first, ofLine + ", which has no `#else` and does not close just the braces it opens");
          }
          open.ifs.pop_back();
        } else {
          open.braces = block.braces;  // the next part begins where the first one did
        }
      }
    } else {
      for (size_t k = first; k < stop; ++k) {
        const char c = text[k];
        if (isBlank(c)) continue;
        if (c == '{') {
          open.braces.push_back(line);
        } else if (c == '}') {
          if (open.braces.empty()) return refuse(k, "a closing brace with no brace open");
          open.braces.pop_back();
        }
        open.last = c;
        open.lastLine = line;
        if (open.ifs.empty()) open.choiceInDeclaration = 0;
      }
    }
    lineStart = lineEnd + 1;
  }
  return true;
}

// Reads the sketch for what of it is code, as far as this test reads it (see above)
static void codeOf(const std::string &sketch, Code &code) {
  code.text = sketch;
  code.read = sketch.size();
  code.why.clear();
  size_t at = 0;
  const char *what = nullptr;
  std::string why;
  if (!blankWhatIsNoCode(sketch, code.text, at, what)) {
    code.read = at;
    why = what;
  }
  // What may stand nowhere, also not in a comment or in a literal
  for (size_t k = 0; k <= code.read && k < sketch.size(); ++k) {
    const bool returnAlone = sketch[k] == '\r' && (k + 1 >= sketch.size() || sketch[k + 1] != '\n');
    if (sketch[k] != '\0' && !returnAlone) continue;
    code.read = k;
    why = returnAlone ? "a carriage return without a line feed after it" : "a NUL character";
    break;
  }
  Open open;
  std::string notRead;
  if (!openAt(code.text, code.read, open, at, notRead)) {
    code.read = at;
    why = notRead;
  }
  if (code.read < sketch.size()) code.why = why + " (line " + std::to_string(lineAt(sketch, code.read)) + ")";
}

// Where the definitions of `name` begin in the code that was read: the lines that are
// `static `, a type and ` <name>() {` there, with nothing else but a comment. The index of
// that last brace, for each. The type is names and `::`, `*`, `&`, `<`, `>`, `,` alone: a
// line with a brace, a `;` or a parenthesis before the name can open something that the
// definition would then stand inside of. And it does not end with `::`: then the line
// defines the function by that name of a namespace or of a struct, `old:: saveModel()`.
static std::vector<size_t> definitionsOf(const Code &code, const char *name) {
  std::vector<size_t> found;
  const std::string &text = code.text;
  const std::string tail = std::string(" ") + name + "() {";
  size_t lineStart = 0;
  while (lineStart < code.read) {
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    size_t end = lineEnd;
    while (end > lineStart && isBlank(text[end - 1])) --end;
    const size_t length = end - lineStart;
    if (end <= code.read && length >= 7 + tail.size() && text.compare(lineStart, 7, "static ") == 0 &&
        text.compare(end - tail.size(), tail.size(), tail) == 0) {
      bool plain = true;
      char last = ' ';  // the type's last character
      for (size_t k = lineStart + 7; k < end - tail.size(); ++k) {
        if (!isNameChar(text[k]) && !isBlank(text[k]) && strchr(":*&<>,", text[k]) == nullptr) plain = false;
        if (!isBlank(text[k])) last = text[k];
      }
      if (plain && last != ':') found.push_back(end - 1);
    }
    lineStart = lineEnd + 1;
  }
  return found;
}

// Whether the definition whose first line ends with the brace at `at` stands where the
// compiler takes it as it is: at the top level of the sketch (inside braces it is a function
// or a type of a struct or of a namespace, and the sketch can have another one by that name
// outside), outside of every `#if` block (inside one the preprocessor decides whether it is
// there), and where a declaration has ended (after `template <typename T>` it would be a
// template, which the sketch can have beside the function that it calls). If not, where it
// stands.
static bool standsOnItsOwn(const Code &code, size_t at, std::string &where) {
  size_t lineStart = code.text.rfind('\n', at);
  lineStart = (lineStart == std::string::npos) ? 0 : lineStart + 1;
  Open open;
  size_t notReadAt = 0;
  if (!openAt(code.text, lineStart, open, notReadAt, where)) return false;
  if (!open.braces.empty()) {
    where = "inside the braces that open in line " + std::to_string(open.braces.back());
  } else if (!open.ifs.empty()) {
    where = "inside the `#if` block that begins in line " + std::to_string(open.ifs.back().line);
  } else if (open.last != '\0' && open.last != ';' && open.last != '}') {
    where = "after the code in line " + std::to_string(open.lastLine) + ", which does not end a declaration (with `;` or `}`)";
  } else if (open.choiceInDeclaration != 0) {
    where = "after the preprocessor's choice in line " + std::to_string(open.choiceInDeclaration) +
            ", which stands in the middle of a declaration (after code that does not end with `;` or `}`)";
  } else {
    return true;
  }
  return false;
}

// Whether a definition that tokensOfBody() read from its first brace at `opens` up to its
// closing brace at `close` ends where this test read the sketch as the compiler does: before
// the first thing that is not read, outside of every `#if` block that begins in it (with the
// closing brace inside one, the preprocessor would decide where the definition ends), and
// at the brace that closes its first one. tokensOfBody() counts the braces of every part of
// a `#if` block and the compiler those of the part it takes: where two parts each close a
// brace, tokensOfBody() ends the definition one brace early, and what follows would go
// unread. If not, what it has.
static bool readToItsEnd(const Code &code, size_t opens, size_t close, std::string &why) {
  if (close >= code.read) {
    why = code.why;
    return false;
  }
  Open open;
  size_t notReadAt = 0;
  if (!openAt(code.text, close, open, notReadAt, why)) return false;
  if (!open.ifs.empty()) {
    why = "its closing brace inside the `#if` block that begins in line " + std::to_string(open.ifs.back().line) +
          ", so that the preprocessor decides where it ends";
    return false;
  }
  // Right before its last brace only its first one is open
  if (open.braces != std::vector<int>(1, lineAt(code.text, opens))) {
    why = "braces that more than one part of a `#if` block opens or closes, so that this test cannot tell which brace "
          "ends it (it counts the braces of every part, and the compiler those of one): it took the one in line " +
          std::to_string(lineAt(code.text, close));
    return false;
  }
  return true;
}

// What is said of a definition that does not stand on its own: what it is, its line, where
// it stands
static const char kNotOnItsOwn[] =
    "%s is defined in line %d %s. This test reads a definition only where the compiler takes it as it "
    "is: at the top level of the sketch, outside of every `#if` block, and where a declaration has "
    "ended. Anywhere else another definition by that name can be the one that the sketch uses, and "
    "this test would not see it. Move the definition there, or teach flash_save_fields_test.cpp to "
    "read it where it is.";

// False, and a failed check, when none of `what` was found (`count` is 0) and the sketch was
// not read to its end: then the test cannot tell whether there is one further on.
static bool found(const Code &code, size_t count, const char *what) {
  const bool looked = count > 0 || code.why.empty();
  check(looked,
        "the sketch has %s, and up to there this test found no %s. From there on it cannot tell what "
        "is code and what is a comment or a text, so it looks no further. Write that line another way, "
        "or teach flash_save_fields_test.cpp to read it.",
        code.why.c_str(), what);
  return looked;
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
// not end, and a trigraph anywhere: `??/` is a backslash to a compiler that is held to the
// standard before C++17 (g++ -std=c++14; the sketch's own build, -std=gnu++14, leaves it).
// A comment that begins in a preprocessor line and goes on in the next one is not looked for
// here: where a comment begins in such a line the reading of what is code knows (not in a
// text, and not behind `//`), it ends at such a comment, and a definition that holds one is
// then not read to its end (readToItsEnd()).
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
  const int firstLine = line;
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
      lineEnds(i, last);
      if (last == i + 1) return fail("a line that goes on in the next one, with a backslash at its end");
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
      if (token.text.back() == '\\') return fail("a preprocessor line that goes on in the next one");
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
      const size_t j = numberEnds(sketch, i);
      if (quoteNotReadAlike(sketch, i, j) != std::string::npos) {
        return fail("a `'` in or after a number that compilers do not read alike");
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
      if (--depth == 0) break;  // the brace that closes the function
    }
  }
  if (depth != 0 || tokens.empty()) return fail("no brace that closes it");
  // A trigraph, in the code, in a literal or in a comment
  line = firstLine;
  for (size_t k = open; k + 2 < i; ++k) {
    if (sketch[k] == '\n') ++line;
    if (sketch[k] == '?' && sketch[k + 1] == '?' && sketch[k + 2] != '\0' && strchr("=/'()!<>-", sketch[k + 2]) != nullptr) {
      return fail("a trigraph (`??` and a third character, which a compiler may read as one other character)");
    }
  }
  return true;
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

// What a write's value is, among the forms this test knows. Only with these is it the
// field's value that reaches the file: a call, a sum, a comparison, `sizeof` or a comma can
// name a field and write something else.
enum class Written { UNKNOWN, WHOLE, SECONDS, CONSTANT };

// The form of the value from `begin` to `end`: `rec.field` (the field as it is),
// `(uint32_t)rec.field` (a time in whole seconds) or one constant alone. With the first two
// the field's name comes back in `field`. Which of the two a field is written in is not for
// the save function to choose: readSaveStatement() holds it to the times named above.
static Written valueForm(const std::vector<Token> &t, size_t begin, size_t end, const std::string &var,
                         std::string &field) {
  field.clear();
  if (end <= begin) return Written::UNKNOWN;
  if (end - begin == 1) {
    const Token &only = t[begin];
    const bool constant = only.kind == Token::STRING || only.kind == Token::NUMBER || only.kind == Token::CHARACTER ||
                          isName(only, "true") || isName(only, "false");
    return constant ? Written::CONSTANT : Written::UNKNOWN;
  }
  const bool cast = end - begin == 6 && isSign(t[begin], "(") && isName(t[begin + 1], "uint32_t") && isSign(t[begin + 2], ")");
  const size_t at = cast ? begin + 3 : begin;
  if (end - at != 3 || !isName(t[at], var) || !isSign(t[at + 1], ".") || t[at + 2].kind != Token::NAME) {
    return Written::UNKNOWN;
  }
  field = t[at + 2].text;
  return cast ? Written::SECONDS : Written::WHOLE;
}

// The fields of which the condition from `begin` to `end` asks whether they are set: one
// question, or several with `||` between them, each of them `rec.field` and then what
// `file` names for that field, to the token. With one of these fields set, the condition
// holds. Under any other condition (`if (false)`, a flag of the program, a limit of its
// own, another field's question put to this one) a write that this test counts could stay
// undone. False then, and `why` says what is wrong, as a sentence.
static bool conditionForm(const SavedFile &file, const std::vector<Token> &t, size_t begin, size_t end,
                          std::set<std::string> &fields, std::string &why) {
  fields.clear();
  why.clear();
  const std::string var = file.var;
  std::set<std::string> asked;  // so far
  size_t at = begin;
  for (;;) {
    size_t stop = at;
    while (stop < end && !isSign(t[stop], "||")) ++stop;
    const std::string part = joined(t, at, stop);
    if (stop < at + 3 || !isName(t[at], var) || !isSign(t[at + 1], ".") || t[at + 2].kind != Token::NAME) {
      why = part.empty() ? "It has nothing on one side of a `||`."
                         : "Its part `" + part + "` does not begin with a field of the record, as `" + var + ".field`.";
      return false;
    }
    const std::string &field = t[at + 2].text;
    const auto named = file.setTests.find(field);
    if (named == file.setTests.end()) {
      why = "It asks `" + part + "`, and flash_save_fields_test.cpp names no question for whether " + var + "." + field +
            " is set. Name the field there, with what it holds while it is not set.";
      return false;
    }
    if (joined(t, at + 3, stop) != named->second.test) {
      why = "It asks `" + part + "`, and the question whether " + var + "." + field + " is set is `" + var + "." + field +
            named->second.test + "`. While it is not set, the field holds " + named->second.unset + ".";
      return false;
    }
    asked.insert(field);
    if (stop == end) {
      fields = asked;
      return true;
    }
    at = stop + 1;  // after the `||`
  }
}

template <size_t N>
static std::set<std::string> setOf(const char *const (&names)[N]) {
  return std::set<std::string>(names, names + N);
}

// The names with commas between them, each with `before` in front of it
static std::string listed(const std::set<std::string> &names, const std::string &before = "") {
  std::string out;
  for (const std::string &name : names) {
    if (!out.empty()) out += ", ";
    out += before + name;
  }
  return out;
}

// The types of a member that this test reads: a member of such a type holds its value in
// its own bytes. A pointer, a `String` or another class can keep it somewhere else.
static const char *const kValueTypes[] = {"bool",    "char",     "int8_t",  "uint8_t",  "int16_t", "uint16_t",
                                          "int32_t", "uint32_t", "int64_t", "uint64_t", "float",   "double"};

// What this test takes from the struct of a record: of each member that is declared plainly
// with one of the types above, the type and whether it is an array. What a form of the two
// functions keeps of a field depends on these:
//  - `h.flag(rec.field);` and a condition that is the field alone keep "set or not", which
//    is the whole value of one `bool` and of nothing else;
//  - `h.number(rec.field);` reads the member's own bytes: the value of any of these members;
//  - `obj["key"] = rec.field;` writes the value of one number, of one `bool` and of a text
//    (`char name[N]`). An array of bytes it writes as a text, up to the first zero byte, an
//    array of `bool` as one value, and `(uint32_t)` of an array is its address.
struct Member {
  std::string type;
  int dims = 0;  // 0: one value. 1: `name[N]`. More: an array of arrays
};
typedef std::map<std::string, Member> Members;

static bool isFlag(const Members &members, const std::string &field) {
  const auto member = members.find(field);
  return member != members.end() && member->second.type == "bool" && member->second.dims == 0;
}

static bool holdsItsValue(const Members &members, const std::string &field) {
  return members.count(field) == 1;
}

static bool isOneValue(const Members &members, const std::string &field) {
  const auto member = members.find(field);
  return member != members.end() && member->second.dims == 0;
}

static bool isText(const Members &members, const std::string &field) {
  const auto member = members.find(field);
  return member != members.end() && member->second.type == "char" && member->second.dims == 1;
}

// The first of these tokens that is one of the words by which a declaration gives a name
// the meaning of a type, or nullptr: `using` (an alias, or a name brought in from a
// namespace), `typedef`, `struct`, `class`, `union` and `enum`, which declare a type also
// without braces (`enum int32_t : bool;`), and `typename` (the type parameter of a template,
// which a lambda can have too: `[]<typename uint32_t>`). This test goes by the names of
// types: it takes what kind of a member a field is from the name of the member's type, and
// it reads `(uint32_t)rec.field` as the field in whole seconds. In the scope that such a
// declaration stands in, one of those names can mean something else from there on. After
// `using int32_t = char[24];` in a record's struct, `int32_t name;` is a text there, and the
// test would read one number. After `using uint32_t = double;` in a save function, the cast
// keeps every digit. So a record's struct and the four functions may hold none of these
// words: the test does not work out which name a declaration gives, or from where to where.
// In the C++14 of the sketch's build (-std=gnu++14) a struct or a function declares a type's
// name by one of these words and in no other way. `typename` is among them because g++ 9,
// 13 and 14 and clang 18 take a lambda's type parameters with that standard as well. A
// struct finds the types of a base class too, and a struct or a function those of a
// `template <...>` ahead of it: the first line of each, a whole line that stands after `;`
// or `}` (standsOnItsOwn()), admits neither.
// (At the top level of the sketch a compiler refuses a second meaning for such a name
// itself, where the first one is declared before it, as <stdint.h> does for the numbers'
// names in every build of the sketch. `bool`, `char`, `float` and `double` cannot be declared
// at all. A name that is declared as something else than a type, a member `float int32_t;`,
// cannot stand for a type after that. What a macro makes of a name the test does not see.
// And a lambda can name a type parameter after a concept's name alone, with none of these
// words (`[&]<Any uint32_t = double>`): that takes C++20, or GCC's -fconcepts, and the
// sketch's build has neither.)
static const Token *typeDeclaredIn(const std::vector<Token> &t) {
  static const char *const kDeclareAType[] = {"using", "typedef", "struct", "class", "union", "enum", "typename"};
  for (const Token &token : t) {
    for (const char *word : kDeclareAType) {
      if (isName(token, word)) return &token;
    }
  }
  return nullptr;
}

// The members of `struct <type> {` that are declared with one of the types above. False
// (and a failed check) when the sketch has not exactly one line `struct <type> {`, or the
// struct has something this test does not read: what tokensOfBody() refuses, a preprocessor
// line (it could choose between two types for one member), parentheses or braces (after a
// function's body, the members would not be told apart rightly), a word that declares a
// type (typeDeclaredIn()), and a declaration that begins with one of the types above and is
// not plain. A member of any other type is not among them.
static bool membersOf(const std::string &sketch, const Code &code, const char *type, Members &members) {
  members.clear();
  const std::string head = std::string("struct ") + type + " {";
  const std::string &text = code.text;
  std::vector<size_t> at;  // the brace of each such line
  size_t lineStart = 0;
  while (lineStart < code.read) {
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = text.size();
    size_t end = lineEnd;
    while (end > lineStart && isBlank(text[end - 1])) --end;
    if (end <= code.read && end - lineStart == head.size() && text.compare(lineStart, head.size(), head) == 0) {
      at.push_back(end - 1);
    }
    lineStart = lineEnd + 1;
  }
  const std::string what = "line `" + head + "`";
  if (!found(code, at.size(), what.c_str())) return false;
  check(at.size() == 1,
        "the sketch has %zu lines `%s` in its code, and this test reads exactly one: it takes from the "
        "struct what kind of a member each field is. If the struct was renamed or its first line is "
        "written another way, change flash_save_fields_test.cpp with it. A copy counts wherever it "
        "stands in the code, also inside a `#if` block: the test does not choose between two.",
        at.size(), head.c_str());
  if (at.size() != 1) return false;
  std::string why;
  const bool alone = standsOnItsOwn(code, at[0], why);
  check(alone, kNotOnItsOwn, ("`struct " + std::string(type) + "`").c_str(), lineAt(sketch, at[0]), why.c_str());
  if (!alone) return false;
  std::vector<Token> all;
  const bool read = tokensOfBody(sketch, at[0], all, why) && readToItsEnd(code, at[0], all.back().at, why);
  check(read,
        "`struct %s` cannot be read by this test: it has %s. Write that another way, or teach "
        "flash_save_fields_test.cpp to read it.",
        type, why.c_str());
  if (!read) return false;

  // Its declarations one by one, without the struct's braces
  const std::vector<Token> t(all.begin() + 1, all.end() - 1);
  const Token *notPlain = nullptr;
  for (const Token &token : t) {
    const bool bracket = isSign(token, "(") || isSign(token, ")") || isSign(token, "{") || isSign(token, "}");
    if (notPlain == nullptr && (token.kind == Token::DIRECTIVE || bracket)) notPlain = &token;
  }
  check(notPlain == nullptr,
        "`struct %s` has more than plain members, in line %d: `%s`\n  This test takes from the struct "
        "what kind of a member each field is (a `bool`, a number, a text), and it reads only members that "
        "are declared one after the other: no preprocessor line, no function, no type of its own and no "
        "braces. Write that another way, or teach flash_save_fields_test.cpp to read it.",
        type, notPlain == nullptr ? 0 : notPlain->line, notPlain == nullptr ? "" : lineOf(sketch, *notPlain).c_str());
  if (notPlain != nullptr) return false;
  // No type is declared in it: a member's kind is taken from the name of its type below
  const Token *declares = typeDeclaredIn(t);
  check(declares == nullptr,
        "`struct %s` has `%s` in line %d: `%s`\n  A declaration with `using`, `typedef`, `struct`, `class`, "
        "`union`, `enum` or `typename` can give a name the meaning of a type, and this test takes what kind "
        "of a member each field is from the name of the member's type: after `using int32_t = char[24];` a "
        "member `int32_t name;` is a text, and the test would read one number. It does not work out which "
        "name such a declaration gives. Declare the type outside of the struct, or teach "
        "flash_save_fields_test.cpp to read it.",
        type, declares == nullptr ? "" : declares->text.c_str(), declares == nullptr ? 0 : declares->line,
        declares == nullptr ? "" : lineOf(sketch, *declares).c_str());
  if (declares != nullptr) return false;
  // Each declaration that begins with one of the types above, name by name: `float name;`,
  // `bool one, two;`, an array, `char name[24];`, and a first value of one token,
  // `bool name = false;`. Nothing else is read. A longer first value has no end that every
  // compiler agrees on: in `bool spare = true ? other = 1.0f, other = 2.0f : false;` GCC ends
  // the declaration at the comma and takes `other` for a second `bool`, and clang reads on
  // to the `;`. A `*`, a `&`, a `:` or a qualifier after the type is not read either.
  const Token *notRead = nullptr;
  size_t begin = 0;
  while (begin < t.size() && notRead == nullptr) {
    size_t end = begin;  // the declaration's `;`
    while (end < t.size() && !isSign(t[end], ";")) ++end;
    bool ofValues = false;
    for (const char *known : kValueTypes) {
      if (isName(t[begin], known)) ofValues = true;
    }
    if (ofValues) {
      bool plain = false;
      size_t i = begin + 1;
      for (;;) {
        if (i >= end || t[i].kind != Token::NAME) break;  // no name where one is due
        const std::string &name = t[i].text;
        ++i;
        Member member;
        member.type = t[begin].text;
        while (i < end && isSign(t[i], "[")) {
          const size_t close = closing(t, i, end);
          if (close == end) break;
          ++member.dims;
          i = close + 1;
        }
        if (i + 1 < end && isSign(t[i], "=") && (t[i + 1].kind == Token::NAME || t[i + 1].kind == Token::NUMBER)) {
          i += 2;  // a first value of one token
        }
        if (i < end && !isSign(t[i], ",")) break;  // something else after the name
        members[name] = member;
        if (i == end) {
          plain = true;  // the whole declaration was read
          break;
        }
        ++i;  // after the `,`: the next name
      }
      if (!plain) notRead = &t[begin];
    }
    begin = end + 1;
  }
  check(notRead == nullptr,
        "`struct %s` has a declaration that this test does not read, in line %d: `%s`\n  The test takes from "
        "the struct what kind of a member each field is (a `bool`, a number, a text). Of a member with a "
        "type that it knows, it reads `float name;`, several names with commas between them, an array "
        "(`char name[24];`) and a first value that is one constant (`bool name = false;`). In a longer "
        "first value one compiler ends the declaration at a comma where another reads on, and this test "
        "would take a name after it for a member. Write the declaration plainly, or teach "
        "flash_save_fields_test.cpp to read it.",
        type, notRead == nullptr ? 0 : notRead->line, notRead == nullptr ? "" : lineOf(sketch, *notRead).c_str());
  if (notRead != nullptr) {
    members.clear();
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------
// One file: its save function against its hash
// ---------------------------------------------------------------------------------------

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
// exactly one, or it has something this test does not read, or a word that declares a type
// (typeDeclaredIn()).
static bool oneFunction(const std::string &sketch, const Code &code, const char *name, std::vector<Token> &tokens) {
  const std::vector<size_t> at = definitionsOf(code, name);
  const std::string what = "definition of " + std::string(name) + "()";
  if (!found(code, at.size(), what.c_str())) return false;
  check(at.size() == 1,
        "the sketch has %zu definitions of %s() in its code whose first line is \"static \", a type and "
        "\" %s() {\", and this test reads exactly one. If the function was renamed or its first line is "
        "written another way, change flash_save_fields_test.cpp with it. A copy counts wherever it stands "
        "in the code, also inside a `#if` block: the test does not choose between two.",
        at.size(), name, name);
  if (at.size() != 1) return false;
  std::string why;
  const bool alone = standsOnItsOwn(code, at[0], why);
  check(alone, kNotOnItsOwn, (std::string(name) + "()").c_str(), lineAt(sketch, at[0]), why.c_str());
  if (!alone) return false;
  const bool read = tokensOfBody(sketch, at[0], tokens, why) && readToItsEnd(code, at[0], tokens.back().at, why);
  check(read,
        "%s() cannot be read by this test: it has %s. Write that another way, or teach "
        "flash_save_fields_test.cpp to read it.",
        name, why.c_str());
  if (!read) return false;
  // No type is declared in it: the lines of its loop are read by their words
  const Token *declares = typeDeclaredIn(tokens);
  check(declares == nullptr,
        "%s() has `%s` in line %d: `%s`\n  A declaration with `using`, `typedef`, `struct`, `class`, `union`, "
        "`enum` or `typename` can give a name the meaning of a type, and this test reads the lines of the "
        "function's loop by their words: after `using uint32_t = double;` the cast `(uint32_t)` no longer "
        "keeps the whole seconds of a time. The test does not work out which name such a declaration gives. "
        "Declare the type outside of the function, or teach flash_save_fields_test.cpp to read it.",
        name, declares == nullptr ? "" : declares->text.c_str(), declares == nullptr ? 0 : declares->line,
        declares == nullptr ? "" : lineOf(sketch, *declares).c_str());
  return declares == nullptr;
}

// Reads what a save function and a hash have alike: one loop over the records, which gets
// its record in its first statement and leaves out the records that are not saved in its
// second, and in which the record is used only as rec.field. Then `rec.field` means the
// same field in both functions, the same records are left out of both, and no record is
// reached in a way this test does not see. False, with failed checks, when it is not so.
static bool readRecordsLoop(const std::string &sketch, const Code &code, const SavedFile &file, const char *fn,
                            FunctionRead &read) {
  if (!oneFunction(sketch, code, fn, read.tokens)) return false;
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

// Where a statement of a save function's loop stands: the conditions it is under, by their
// places in SaveRead::conditions, and whether it, or one of those, comes after an `else`
struct Place {
  std::vector<size_t> under;
  bool afterElse = false;
};

// What a save function's loop holds, as far as it is read
struct SaveRead {
  struct Condition {
    size_t begin = 0;
    size_t end = 0;
    int line = 0;
    bool known = false;                // it has a form this test reads
    std::set<std::string> fields;      // the fields of which it asks whether they are set
    int ownWrites = 0;                 // the writes that are done whenever it holds
    Place place;
  };
  struct ValueWrite {                  // a write whose value is a field
    std::string field;
    std::string key;                   // as it is spelled, with its quotes
    bool inSeconds = false;            // written as (uint32_t)rec.field
    int line = 0;
    Place place;
  };
  std::set<std::string> written;       // the fields that a write's value is
  std::set<std::string> inSeconds;     // those of them that are written as (uint32_t)rec.field
  std::vector<ValueWrite> valueWrites; // each of those writes
  std::map<std::string, int> keys;     // how often each key is written
  std::vector<Condition> conditions;   // of every `if`
  bool shapes = true;                  // every statement was one this test knows
};

// How many of these statements are writes that are done whenever the statements are reached:
// under no further condition, and not after an `else`. (What is neither a write nor an `if`
// nor a block fails where it is read.)
static int writesOfTheirOwn(const std::vector<Statement> &statements) {
  int writes = 0;
  for (const Statement &s : statements) {
    if (s.kind == Statement::SIMPLE) ++writes;
    if (s.kind == Statement::BLOCK) writes += writesOfTheirOwn(s.then);
  }
  return writes;
}

// Reads one statement of a save function's loop after the record's entry is made: a write,
// or an `if` around writes. Returns how many writes it holds.
static int readSaveStatement(const SavedFile &file, const std::vector<Token> &t, const Statement &s, const Place &place,
                             SaveRead &read) {
  const char *fn = file.saveFunction;
  const int line = t[s.begin].line;
  if (s.kind == Statement::BLOCK) {
    int writes = 0;
    for (const Statement &inner : s.then) writes += readSaveStatement(file, t, inner, place, read);
    return writes;
  }
  if (s.kind == Statement::IF) {
    const std::string condition = joined(t, s.condBegin, s.condEnd);
    SaveRead::Condition c;
    std::string why;
    const bool known = conditionForm(file, t, s.condBegin, s.condEnd, c.fields, why);
    check(known,
          "%s() has a condition that this test does not read, in line %d: `if(%s)`\n  %s\n  Around a write "
          "the test knows one question for each field: whether it is set, asked in the way that "
          "flash_save_fields_test.cpp names for that field, and several such questions with `||` between "
          "them. Under any other condition a write that this test counts could stay undone for a value "
          "that is to be saved: what is right for one field leaves out values of another, as `> 0.0f` "
          "does every place west of Greenwich and `> 0` a report of zero bars. If the field is to count "
          "as set another way, change its question there.",
          fn, line, condition.c_str(), why.c_str());
    c.known = known;
    c.begin = s.condBegin;
    c.end = s.condEnd;
    c.line = line;
    c.ownWrites = writesOfTheirOwn(s.then);
    c.place = place;
    Place inside = place;  // of what the condition decides
    inside.under.push_back(read.conditions.size());
    Place otherwise = place;  // of what comes after its `else`
    otherwise.afterElse = true;
    read.conditions.push_back(c);
    int writes = 0;
    for (const Statement &inner : s.then) writes += readSaveStatement(file, t, inner, inside, read);
    for (const Statement &inner : s.orElse) writes += readSaveStatement(file, t, inner, otherwise, read);
    check(writes > 0,
          "%s() has a condition that decides no write, in line %d: `if(%s)`\n  This test takes a field "
          "that only a condition names for saved when the condition decides a write. If the write was "
          "taken out, take out the condition too.",
          fn, line, condition.c_str());
    if (!known || writes == 0) read.shapes = false;
    return writes;
  }
  // A write: obj["key"] = <value>;
  const size_t b = s.begin;
  const bool write = s.end - b >= 7 && isName(t[b], "obj") && isSign(t[b + 1], "[") && t[b + 2].kind == Token::STRING &&
                     isSign(t[b + 3], "]") && isSign(t[b + 4], "=");
  check(write,
        "%s() has a statement in its loop that this test does not read, in line %d: `%s`\n  After the "
        "record's entry is made, the test knows a write, `obj[\"key\"] = <value>;`, and `if (<condition>)`, "
        "with or without `else`, around writes. If the function is to save a field another way, or to "
        "leave out other records, teach flash_save_fields_test.cpp that.",
        fn, line, joined(t, s.begin, s.end).c_str());
  if (!write) {
    read.shapes = false;
    return 0;
  }
  // The key as it is spelled is the key: "\x6e" and "n" are one key to the compiler and two here
  const std::string &key = t[b + 2].text;
  const bool plainKey = key.size() > 2 && key.find('\\') == std::string::npos;
  check(plainKey,
        "%s() writes obj[%s], in line %d: a key that this test does not read, because it is empty or has "
        "a backslash. Two keys that are spelled differently can be one key to the compiler, and the "
        "later write would take the earlier one's place in the file unseen. Spell the key plainly.",
        fn, key.c_str(), line);
  const int times = ++read.keys[key];
  check(times == 1,
        "%s() writes obj[%s] a second time, in line %d. The later write takes the earlier one's place in "
        "the file, and this test would count the fields of both as saved. Teach "
        "flash_save_fields_test.cpp which of the two counts.",
        fn, key.c_str(), line);
  std::string field;
  const Written written = valueForm(t, b + 5, s.end - 1, file.var, field);
  check(written != Written::UNKNOWN,
        "%s() writes obj[%s] with a value that this test does not read, in line %d: `%s`\n  The test knows "
        "`%s.field` (the field as it is), `(uint32_t)%s.field` (for the times that it names as saved in "
        "whole seconds) and one constant alone. Only then is it the field's value that reaches the file: "
        "a call, a sum, a comparison, `sizeof` or a comma can name a field and write something else. If a "
        "field is to be saved another way, teach flash_save_fields_test.cpp that form.",
        fn, key.c_str(), line, joined(t, b + 5, s.end - 1).c_str(), file.var, file.var);
  // Which fields are written in whole seconds is said above, and not chosen here
  const bool aTime = file.inSeconds.count(field) == 1;
  const bool castKept = written != Written::SECONDS || aTime;
  check(castKept,
        "%s() writes obj[%s] as `(uint32_t)%s.%s`, in line %d, and this test does not name %s.%s as a time "
        "that is saved in whole seconds. The cast keeps the whole part of a value that is not below zero, "
        "and nothing else: a level of 12.7 would come back as 12, and this test would count the field as "
        "saved. Write the field as it is. If it is a time of which only the whole second counts, name it "
        "in flash_save_fields_test.cpp with the times that are saved so.",
        fn, key.c_str(), file.var, field.c_str(), line, file.var, field.c_str());
  const bool wholeKept = written != Written::WHOLE || !aTime;
  check(wholeKept,
        "%s() writes obj[%s] as `%s.%s`, in line %d, and this test names %s.%s as a time that is saved in "
        "whole seconds, as `(uint32_t)%s.%s`. Written as it is, a `double` that a `float` holds exactly "
        "gets seven digits from ArduinoJson, and a whole time can come back minutes off. Write it through "
        "the cast, or take the field out of the times that flash_save_fields_test.cpp names so.",
        fn, key.c_str(), file.var, field.c_str(), line, file.var, field.c_str(), file.var, field.c_str());
  if (!plainKey || times != 1 || written == Written::UNKNOWN || !castKept || !wholeKept) read.shapes = false;
  if (written == Written::WHOLE || written == Written::SECONDS) {
    read.written.insert(field);
    SaveRead::ValueWrite valueWrite;
    valueWrite.field = field;
    valueWrite.key = key;
    valueWrite.inSeconds = written == Written::SECONDS;
    valueWrite.line = line;
    valueWrite.place = place;
    read.valueWrites.push_back(valueWrite);
  }
  if (written == Written::SECONDS) read.inSeconds.insert(field);
  return 1;
}

// Whether `field` is saved whenever it is set, at a place under conditions. Each of them has
// to ask whether the field itself is set, or for every field that it is saved with (it
// means something while any one of those is set), so that what is set is written, and
// nothing may come after an `else`. And where a condition counts by what the field is saved
// with, one of the conditions around the place asks for just those fields. Where each asks
// for more, the sketch writes the field while none of them is set: it and the list of this
// test do not say the same of the field, and a list that names too little would let pass a
// condition that leaves the unnamed field out. Says what is wrong when it is not so. `how`
// is what stands there: "writes" for a write of the field's value, "saves the flag" for the
// condition that is the flag alone.
static bool heldAtItsPlace(const SavedFile &file, const std::vector<Token> &t, const SaveRead &read, const char *how,
                           const std::string &field, const Place &place, int line) {
  check(!place.afterElse,
        "%s() %s %s.%s after an `else`, in line %d: only while a condition does not hold. This test "
        "does not read that form: a field that it counts as saved could stay unwritten while it is set. "
        "Write the field another way, or teach flash_save_fields_test.cpp what that form saves.",
        file.saveFunction, how, file.var, field.c_str(), line);
  if (place.afterElse) return false;
  const std::string var = file.var;
  static const std::set<std::string> kNothing;
  const auto with = file.savedWith.find(field);
  const bool named = with != file.savedWith.end();
  const std::set<std::string> &group = named ? with->second : kNothing;  // what the field is saved with
  const std::string namedAs = listed(group, var + ".");
  bool held = true;
  bool justThose = false;                            // a condition asks for what the field is saved with, and no more
  std::vector<const SaveRead::Condition *> forMore;  // the conditions that ask for that, and for other fields
  for (const size_t n : place.under) {
    const SaveRead::Condition &c = read.conditions[n];
    if (!c.known) {
      held = false;  // what it asks was not read, and that was said
      continue;
    }
    const bool itself = c.fields.count(field) == 1;
    std::set<std::string> leftOut;  // of what the field is saved with
    for (const std::string &other : group) {
      if (c.fields.count(other) == 0) leftOut.insert(other);
    }
    const bool together = named && leftOut.empty();
    const std::string partly = !named ? ""
                                      : ", nor for all that flash_save_fields_test.cpp names as saved with it (" + namedAs +
                                            "): it leaves out " + listed(leftOut, var + ".");
    check(itself || together,
          "%s() %s %s.%s only while `if(%s)` holds, in line %d (the condition is in line %d), and that "
          "condition does not ask whether %s.%s is set%s. This test counts the field as saved, and it would "
          "stay unwritten while it is set.\n  Under a condition the test knows a field's write when the "
          "condition asks whether that field itself is set (what is not set needs no write), or for every "
          "field that flash_save_fields_test.cpp names as saved with it. The field means something while "
          "any one of those is set, so a condition that leaves one out leaves the write undone while that "
          "one alone is set: one that asks for a place's latitude alone leaves out the time of a place on "
          "the equator. If %s.%s means something only together with what the condition asks for, name that "
          "there. If not, take it out of the condition.",
          file.saveFunction, how, file.var, field.c_str(), joined(t, c.begin, c.end).c_str(), line, c.line, file.var,
          field.c_str(), partly.c_str(), file.var, field.c_str());
    if (!itself && !together) {
      held = false;
      continue;
    }
    if (itself) continue;
    if (c.fields == group) {
      justThose = true;
    } else {
      forMore.push_back(&c);
    }
  }
  // The sketch and the list say the same: one condition asks for just what is named
  std::string more;  // what the conditions ask for beyond that, where none asks for just that
  if (!justThose) {
    for (const SaveRead::Condition *c : forMore) {
      std::set<std::string> beyond;
      for (const std::string &asked : c->fields) {
        if (group.count(asked) == 0) beyond.insert(asked);
      }
      if (!more.empty()) more += ", and ";
      more += "`if(" + joined(t, c->begin, c->end) + ")` in line " + std::to_string(c->line) + " asks for " +
              listed(beyond, var + ".") + " as well";
    }
  }
  check(more.empty(),
        "%s() %s %s.%s under a condition that asks for more than flash_save_fields_test.cpp names as saved "
        "with that field (%s), in line %d: %s. No condition around it asks for just what is named, so the "
        "sketch and the test do not say the same of %s.%s, and the test cannot tell which is right.\n  If "
        "the field means something while one of those other fields alone is set, name that one as saved "
        "with it too: a condition that later leaves it out then fails, as one that asks for a place's "
        "latitude alone has to for the place's time. If it does not, put it under a condition that asks "
        "for %s alone.",
        file.saveFunction, how, file.var, field.c_str(), namedAs.c_str(), line, more.c_str(), file.var, field.c_str(),
        namedAs.c_str());
  if (!more.empty()) held = false;
  return held;
}

// Holds a file's two lists against each other. True when both functions were read to their
// ends, so that the lists were compared at all (whatever the comparison said).
static bool checkFile(const std::string &sketch, const SavedFile &file, FieldSets *sets) {
  Code code;  // what of the sketch is code: a definition is looked for in that alone
  codeOf(sketch, code);
  FunctionRead save, hash;
  const bool saveRead = readRecordsLoop(sketch, code, file, file.saveFunction, save);
  const bool hashRead = readRecordsLoop(sketch, code, file, file.hashFunction, hash);
  Members members;  // what kind of a member each field is, by the record's struct
  const bool structRead = membersOf(sketch, code, file.recordType, members);
  if (!saveRead || !hashRead || !structRead) return false;
  const std::string var = file.var;
  bool shapes = true;

  // How the hash has to read what it reads only as known or not: by the field's own question
  struct KnownOrNot {
    std::string field;
    std::string readAs;  // in joined()'s form
  };
  std::vector<KnownOrNot> knownOrNot;
  for (const std::string &field : file.knownOrNot) {
    const auto named = file.setTests.find(field);
    const bool asked = named != file.setTests.end();
    check(asked,
          "flash_save_fields_test.cpp names %s.%s as read by %s() only as known or not, and names no "
          "question for whether that field is set: the hash has to ask the one that decides the field's "
          "write.",
          file.var, field.c_str(), file.hashFunction);
    if (!asked) return false;
    knownOrNot.push_back({field, "h.flag(" + var + "." + field + named->second.test + ");"});
  }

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
      for (const KnownOrNot &k : knownOrNot) {
        if (text == k.readAs) known = &k;
        if (named.count(k.field) == 1) meant = &k;
      }
      if (byValue) {
        hashedByValue.insert(t[b + 6].text);
        // h.flag() keeps only "set or not": that is the whole value of a bool, and of nothing else
        const bool lossless = !isName(t[b + 2], "flag") || isFlag(members, t[b + 6].text);
        check(lossless,
              "%s() reads %s.%s with h.flag(), in line %d, which keeps only whether a value is set, and "
              "`struct %s` does not declare %s as a `bool`: a change of its value would not change the "
              "hash.\n  Read a number with h.number() and a text with h.text(). If only whether the value "
              "is known must be right after a restart, name that form in flash_save_fields_test.cpp, as "
              "for the fields that are read as known or not.",
              file.hashFunction, file.var, t[b + 6].text.c_str(), t[b].line, file.recordType, t[b + 6].text.c_str());
        if (!lossless) shapes = false;
        // h.number() reads the bytes of the member itself: they are its value, or they are not
        const bool itsValue = !isName(t[b + 2], "number") || holdsItsValue(members, t[b + 6].text);
        check(itsValue,
              "%s() reads %s.%s with h.number(), in line %d, which reads the bytes of the member itself, and "
              "`struct %s` does not declare %s as a number, a `bool` or a `char`, or an array of these, in a "
              "way that this test reads. Of a member that keeps its value somewhere else (a pointer, a "
              "`String`) those bytes can stay as they are while the value changes, and the hash with them.\n"
              "  Read a text with h.text(). If the member is a number of a type that "
              "flash_save_fields_test.cpp does not name yet, name the type there.",
              file.hashFunction, file.var, t[b + 6].text.c_str(), t[b].line, file.recordType, t[b + 6].text.c_str());
        if (!itsValue) shapes = false;
        // Of a text h.number() reads more than its value: every byte of the array, where the
        // file keeps the text up to its first zero byte
        const bool noMore = !isName(t[b + 2], "number") || !isText(members, t[b + 6].text);
        check(noMore,
              "%s() reads %s.%s with h.number(), in line %d, and `struct %s` declares %s as a text (`char "
              "%s[N]`). h.number() reads every byte of the array, and %s() writes the text up to its first "
              "zero byte: what stands after that byte can change the hash while the file stays as it is, and "
              "a save is then done for nothing.\n  Read a text with h.text().",
              file.hashFunction, file.var, t[b + 6].text.c_str(), t[b].line, file.recordType, t[b + 6].text.c_str(),
              t[b + 6].text.c_str(), file.saveFunction);
        if (!noMore) shapes = false;
        // h.text() reads bytes up to the first zero byte: the value of a text, and of nothing else
        const bool aText = !isName(t[b + 2], "text") || isText(members, t[b + 6].text);
        check(aText,
              "%s() reads %s.%s with h.text(), in line %d, which reads bytes up to the first zero byte, and "
              "`struct %s` does not declare %s as a text (`char %s[N]`) in a way that this test reads. Of a "
              "number those bytes are not its value, and of a pointer the test cannot tell what they are.\n"
              "  Read a number with h.number() and a `bool` with h.flag().",
              file.hashFunction, file.var, t[b + 6].text.c_str(), t[b].line, file.recordType, t[b + 6].text.c_str(),
              t[b + 6].text.c_str());
        if (!aText) shapes = false;
      } else if (known != nullptr) {
        ++hashedKnown[known->field];
      } else {
        shapes = false;
      }
      if (!byValue && known == nullptr && meant != nullptr) {
        check(false,
              "%s() is to read %s.%s only as known or not, as `%s` and nowhere else: its value is a reading "
              "that every report changes, and whether it is known is the question that decides its write in "
              "%s(). It has `%s` in line %d.",
              file.hashFunction, file.var, meant->field.c_str(), meant->readAs.c_str(), file.saveFunction, text.c_str(),
              t[b].line);
      } else {
        check(byValue || known != nullptr,
              "%s() has a statement in its loop that this test does not read, in line %d: `%s`\n  The test "
              "knows `h.text(%s.field);`, `h.number(%s.field);`, `h.flag(%s.field);` and, for a field that it "
              "names as known or not, `h.flag()` of the question whether that field is set: only these make a "
              "field one that the hash reads. If the hash is to read a field another way, or to leave out "
              "other records, teach flash_save_fields_test.cpp that.",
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
    for (size_t n = 3; n < s.size(); ++n) readSaveStatement(file, t, s[n], Place(), saveLoop);
    if (!saveLoop.shapes) shapes = false;

    // A write holds its field's value: of one number, of one `bool` and of a text
    for (const SaveRead::ValueWrite &w : saveLoop.valueWrites) {
      const bool whole = isOneValue(members, w.field) || (!w.inSeconds && isText(members, w.field));
      check(whole,
            "%s() writes obj[%s] as `%s%s.%s`, in line %d, and `struct %s` does not declare %s as one number, "
            "one `bool` or a text (`char %s[N]`) in a way that this test reads. Only of these does the test "
            "know that such a write holds the value: an array of bytes is written as a text, up to its "
            "first zero byte, an array of `bool` as one value, and `(uint32_t)` of an array is its address. "
            "What ArduinoJson makes of another type the test cannot tell.\n  If the member is a number of a "
            "type that flash_save_fields_test.cpp does not name yet, name the type there. If the field is "
            "to be saved another way, teach the test that form.",
            file.saveFunction, w.key.c_str(), w.inSeconds ? "(uint32_t)" : "", file.var, w.field.c_str(), w.line,
            file.recordType, w.field.c_str(), w.field.c_str());
      if (!whole) shapes = false;
    }

    // A write under a condition is done whenever its field is set
    for (const SaveRead::ValueWrite &w : saveLoop.valueWrites) {
      if (!heldAtItsPlace(file, t, saveLoop, "writes", w.field, w.place, w.line)) shapes = false;
    }

    for (const SaveRead::Condition &c : saveLoop.conditions) {
      const std::string condition = joined(t, c.begin, c.end);
      for (const std::string &field : c.fields) {
        if (saveLoop.written.count(field) == 1) continue;  // the condition decides whether it is written
        const bool alone = condition == var + "." + field;
        check(alone,
              "%s() names %s.%s in a condition, in line %d: `if(%s)`, and writes its value nowhere.\n  This "
              "test takes such a field for saved only when the condition is the field alone, `if (%s.%s)`: "
              "a flag that the condition itself saves. If the field's write was taken out, take the field "
              "out of the condition too.",
              file.saveFunction, file.var, field.c_str(), c.line, condition.c_str(), file.var, field.c_str());
        const bool flag = isFlag(members, field);
        check(!alone || flag,
              "%s() saves %s.%s only as set or not: `if(%s)` decides a write, in line %d, and no write "
              "holds the field's value. `struct %s` does not declare %s as a `bool`, so a change of its "
              "value that leaves it set would not be saved. Write the value, or take the field out of the "
              "condition.",
              file.saveFunction, file.var, field.c_str(), condition.c_str(), c.line, file.recordType, field.c_str());
        // The file says whether the flag is set by a write that is done whenever the condition holds
        const bool told = c.ownWrites > 0;
        check(!alone || !flag || told,
              "%s() saves the flag %s.%s by `if(%s)` alone, in line %d, and every write that this condition "
              "decides stands under a further condition or after the `else`. While that one is not done, "
              "nothing in the file says whether the flag is set, and this test would count the flag as "
              "saved. Give the flag a write right under its own condition, as `obj[\"key\"] = true;`.",
              file.saveFunction, file.var, field.c_str(), condition.c_str(), c.line);
        if (alone && flag && told && heldAtItsPlace(file, t, saveLoop, "saves the flag", field, c.place, c.line)) {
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

  // What is saved in whole seconds is a time that the next report brings again: a reading.
  // Of a field that the hash reads, the file has to hold the value.
  for (const std::string &field : saveLoop.inSeconds) {
    check(hashed.count(field) == 0,
          "%s() saves %s.%s in whole seconds, as `(uint32_t)%s.%s`, and %s() reads the field. The file "
          "then holds less than the value that the hash reads: a setting of 12.5 would come back as 12, "
          "and a change that the cast drops would ask for a save that puts the same text on the chip. "
          "Save the field as it is, or take it out of the hash. If it is a time of which only the whole "
          "second counts, teach flash_save_fields_test.cpp that.",
          file.saveFunction, file.var, field.c_str(), file.var, field.c_str(), file.hashFunction);
  }

  // The hash reads nothing that is not saved
  for (const std::string &field : hashed) {
    check(saved.count(field) == 1,
          "%s() reads %s.%s, which %s() does not save. A change of it would ask for a save that puts "
          "the same text on the chip. Save the field, or take it out of the hash.",
          file.hashFunction, file.var, field.c_str(), file.saveFunction);
  }

  // What is read as "known or not" is read so, once
  for (const KnownOrNot &k : knownOrNot) {
    const auto read = hashedKnown.find(k.field);
    const bool so = read != hashedKnown.end() && read->second == 1 && hashedByValue.count(k.field) == 0;
    check(so,
          "%s() is to read %s.%s only as known or not, as `%s` and nowhere else: its value is a reading "
          "that every report changes, and whether it is known is the question that decides its write in "
          "%s().",
          file.hashFunction, file.var, k.field.c_str(), k.readAs.c_str(), file.saveFunction);
    check(saved.count(k.field) == 1, "%s() no longer saves %s.%s", file.saveFunction, file.var, k.field.c_str());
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
// knows: fields read by their value, two read as known or not (volts, bars), one saved as a
// flag by a condition alone (removalPending), readings (level, voltsEpoch), a place whose
// two parts are saved while either is set, and the place's time with them (placeEpoch,
// which is saved with both parts), members that are not saved, one of which only a comment
// and a message name, and code around the loop. As it stands the reading has to pass it.
// Each case below changes it in one place.
static const char kModelSketch[] = R"MODEL(
struct ModelRecord {
  char clientUid[48];
  char label[24];
  uint8_t kind;          // not saved
  float level;           // a reading
  bool alarmActive;
  float volts;           // 0: not known
  double voltsEpoch;
  float latitude;        // 0 at both: no place known. Below zero south of the equator
  float longitude;       // and west of Greenwich
  double placeEpoch;     // since when it is there: a reading, saved with the place
  int8_t bars;           // -1: not known. 0 bars is a report
  bool removalPending;   // saved by a condition alone
  bool muted;            // not saved
  char runtimeOnly[8];
  char owner[16];        // these three: not saved as the model stands, and some cases save them
  double removalEpoch;
  double readingEpoch;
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
    h.number(rec.latitude);
    h.number(rec.longitude);
    h.flag(rec.bars >= 0);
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
    if (rec.latitude != 0.0f || rec.longitude != 0.0f) {
      obj["lat"] = rec.latitude;
      obj["lon"] = rec.longitude;
      obj["pe"] = (uint32_t)rec.placeEpoch;
    }
    if (rec.bars >= 0) obj["b"] = rec.bars;
  }
  Serial.println(F("model saved, rec.runtimeOnly left out"));
  writeModel(doc);
#endif
}
)MODEL";

// What the test knows of the model's fields, as of the sketch's above
static const char *const kModelReadings[] = {"level", "voltsEpoch", "placeEpoch", "readingEpoch", "removalEpoch"};
static const char *const kModelKnownOrNot[] = {"volts", "bars"};
static const SavedWith kModelSavedWith[] = {
  {"voltsEpoch", {"volts"}},
  {"placeEpoch", {"latitude", "longitude"}},  // a place is known while either part is not 0
  {"removalEpoch", {"removalPending"}},
};
static const SetTest kModelSetTests[] = {
  {"label", "[0]!='\\0'", "an empty text"},
  {"kind", "", "0"},
  {"level", ">0.0f", "0"},
  {"alarmActive", "", "false"},
  {"volts", ">0.0f", "0: not known"},
  {"voltsEpoch", ">0.0", "0: no time"},
  {"latitude", "!=0.0f", "0, and the longitude too: no place is known. South of the equator it is below zero"},
  {"longitude", "!=0.0f", "0, and the latitude too: no place is known. West of Greenwich it is below zero"},
  {"bars", ">=0", "-1: not known. 0 bars is a report"},
  {"removalPending", "", "false"},
  {"removalEpoch", ">0", "0: no time"},
  {"muted", "", "false"},
  {"readingEpoch", ">0.0", "0: no time"},
};
static const char *const kModelInSeconds[] = {"voltsEpoch", "placeEpoch", "removalEpoch", "readingEpoch"};

// What the reading has to take from the model as it stands
static const char *const kModelSaved[] = {"clientUid",  "label",    "level",     "alarmActive", "volts",         "voltsEpoch",
                                          "latitude",   "longitude", "placeEpoch", "bars",        "removalPending"};
static const char *const kModelHashed[] = {"clientUid", "label", "alarmActive", "volts", "latitude", "longitude", "bars",
                                           "removalPending"};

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
  {"a second skip after a block comment over two lines, told with its line", "obj[\"l\"] = rec.level;",
   "/* the level,\n       as it was reported */\n    if (rec.kind == 1) continue;\n    obj[\"l\"] = rec.level;",
   "saveModel() has a statement in its loop that this test does not read, in line 55: `continue;`"},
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
   "obj[\"rp\"] = true;\n    } else {\n      obj[\"o\"] = rec.owner;\n    }", "saveModel() writes rec.owner after an `else`"},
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
  {"a hashed field's line in a comment that begins with /*/", "h.text(rec.label);", "/*/ h.text(rec.label); /* */",
   "saves rec.label, which modelKeyHash() does not read"},
  {"a comment that takes the next line with it, with blanks after the backslash", "h.flag(rec.alarmActive);",
   "// the alarm \\  \n    h.flag(rec.alarmActive);", "modelKeyHash() cannot be read by this test"},
  {"a comment that takes the next line with it, with Windows line ends", "h.flag(rec.alarmActive);",
   "// the alarm \\\r\n    h.flag(rec.alarmActive);", "modelKeyHash() cannot be read by this test"},
  {"a hashed field read through a cast", "h.text(rec.label);", "h.text((const char *)rec.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a field handed to another hash", "h.text(rec.label);", "other.text(rec.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"another record's field in the hash", "h.text(rec.label);", "h.text(spare.label);",
   "modelKeyHash() has a statement in its loop that this test does not read"},
  {"a text read with h.flag(), which keeps only whether it is set", "h.text(rec.label);", "h.flag(rec.label);",
   "modelKeyHash() reads rec.label with h.flag(), in line 28, which keeps only whether a value is set, and "
   "`struct ModelRecord` does not declare label as a `bool`"},
  {"a flag that became an array", "bool removalPending;", "bool removalPending[2];",
   "modelKeyHash() reads rec.removalPending with h.flag()"},
  {"a flag that became an array, between two flags in one line", "bool alarmActive;", "bool spare, alarmActive[2], last;",
   "modelKeyHash() reads rec.alarmActive with h.flag()"},
  {"a member that keeps its value somewhere else, read by its own bytes", "float latitude;", "String latitude;",
   "modelKeyHash() reads rec.latitude with h.number(), in line 31, which reads the bytes of the member itself, and "
   "`struct ModelRecord` does not declare latitude as a number"},
  {"a pointer, read by its own bytes", "float latitude;", "const float *latitude;",
   "modelKeyHash() reads rec.latitude with h.number()"},
  {"a number of a type that the test does not name", "float latitude;", "long double latitude;",
   "modelKeyHash() reads rec.latitude with h.number()"},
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
  {"the hash reads a field that is not saved", "h.text(rec.label);", "h.text(rec.label);\n    h.text(rec.runtimeOnly);",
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
  {"a flag's condition names more than the flag", "if (rec.removalPending) {", "if (rec.removalPending || rec.level > 0.0f) {",
   "saveModel() names rec.removalPending in a condition"},
  {"a key is written a second time", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"n\"] = \"\";",
   "saveModel() writes obj[\"n\"] a second time"},
  // A write's value that is not the field's value, or not only that
  {"a field named only inside sizeof", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = sizeof(rec.alarmActive);",
   "saveModel() writes obj[\"a\"] with a value that this test does not read, in line 54: `sizeof(rec.alarmActive)`\n"},
  {"a field before a comma in parentheses, whose value is thrown away", "obj[\"a\"] = rec.alarmActive;",
   "obj[\"a\"] = (rec.alarmActive, false);", "saveModel() writes obj[\"a\"] with a value that this test does not read"},
  {"a field that only chooses between two constants", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = rec.alarmActive ? 1 : 1;",
   "saveModel() writes obj[\"a\"] with a value that this test does not read"},
  {"a field multiplied by zero", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level * 0;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a field compared, so that only set or not is written", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level > 0.0f;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a field handed to a function", "obj[\"l\"] = rec.level;", "obj[\"l\"] = roundf((float)rec.level * 10.0f) / 10.0f;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a field through a cast that keeps less of it", "obj[\"l\"] = rec.level;", "obj[\"l\"] = (bool)rec.level;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a write's value is a variable of the program", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = gLastAlarm;",
   "saveModel() writes obj[\"a\"] with a value that this test does not read"},
  {"a write's value is the field of something else", "obj[\"l\"] = rec.level;", "obj[\"l\"] = gSpare.level;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a write's value is a field in parentheses, a form the reading was not taught", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = (rec.level);", "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a comma after a write's value", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level, rec.owner;",
   "saveModel() writes obj[\"l\"] with a value that this test does not read"},
  {"a write's value changes something on its way", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = gLastAlarm = rec.alarmActive;",
   "saveModel() writes obj[\"a\"] with a value that this test does not read"},
  {"a write's value is taken from the entry itself", "obj[\"a\"] = rec.alarmActive;", "obj[\"a\"] = obj[\"c\"];",
   "saveModel() writes obj[\"a\"] with a value that this test does not read"},
  // A form that is known for one field, used for another
  {"a field that the hash reads, written through the cast for times", "obj[\"a\"] = rec.alarmActive;",
   "obj[\"a\"] = (uint32_t)rec.alarmActive;",
   "saveModel() writes obj[\"a\"] as `(uint32_t)rec.alarmActive`, in line 54, and this test does not name rec.alarmActive as a "
   "time"},
  {"a level written through the cast for times, which keeps 12 of 12.7", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = (uint32_t)rec.level;",
   "saveModel() writes obj[\"l\"] as `(uint32_t)rec.level`, in line 53, and this test does not name rec.level as a time"},
  {"a time written without its cast", "obj[\"ve\"] = (uint32_t)rec.voltsEpoch;", "obj[\"ve\"] = rec.voltsEpoch;",
   "saveModel() writes obj[\"ve\"] as `rec.voltsEpoch`, in line 57, and this test names rec.voltsEpoch as a time"},
  {"an array of bytes written as it is, which ArduinoJson writes as a text up to the first zero byte", "float level;",
   "uint8_t level[4];",
   "saveModel() writes obj[\"l\"] as `rec.level`, in line 53, and `struct ModelRecord` does not declare level as one number"},
  {"a text that became an array of texts, written as it is", "char label[24];", "char label[2][24];",
   "saveModel() writes obj[\"n\"] as `rec.label`, in line 52, and `struct ModelRecord` does not declare label as one number"},
  {"an array of flags written as it is, of which one value is written", "bool alarmActive;", "bool spare, alarmActive[2];",
   "saveModel() writes obj[\"a\"] as `rec.alarmActive`"},
  {"a time that became an array, written through the cast: its address", "double voltsEpoch;", "double voltsEpoch[2];",
   "saveModel() writes obj[\"ve\"] as `(uint32_t)rec.voltsEpoch`, in line 57, and `struct ModelRecord` does not declare "
   "voltsEpoch as one number"},
  {"a time that became a text, written through the cast: its address", "double voltsEpoch;", "char voltsEpoch[8];",
   "saveModel() writes obj[\"ve\"] as `(uint32_t)rec.voltsEpoch`"},
  {"a saved member of a type that the test does not name", "float level;", "long level;",
   "saveModel() writes obj[\"l\"] as `rec.level`"},
  {"a saved member that the struct does not declare where the test reads it", "float level;", "",
   "saveModel() writes obj[\"l\"] as `rec.level`"},
  {"a time that is saved in whole seconds, read by the hash", "h.text(rec.label);",
   "h.text(rec.label);\n    h.number(rec.voltsEpoch);", "saveModel() saves rec.voltsEpoch in whole seconds"},
  {"a longitude's write under `> 0.0f`, which leaves out every place west of Greenwich", "      obj[\"lon\"] = rec.longitude;",
   "      if (rec.longitude > 0.0f) obj[\"lon\"] = rec.longitude;",
   "It asks `rec.longitude>0.0f`, and the question whether rec.longitude is set is `rec.longitude!=0.0f`. While it is not "
   "set, the field holds 0, and the latitude too: no place is known. West of Greenwich it is below zero."},
  {"the place's block asks `> 0.0f` of the longitude", "|| rec.longitude != 0.0f) {", "|| rec.longitude > 0.0f) {",
   "saveModel() has a condition that this test does not read, in line 62: "
   "`if(rec.latitude!=0.0f||rec.longitude>0.0f)`\n  It asks `rec.longitude>0.0f`, and the question whether rec.longitude is "
   "set is `rec.longitude!=0.0f`."},
  {"the place's block asks `> 0.0f` of the latitude, which leaves out every place south of the equator",
   "if (rec.latitude != 0.0f ||", "if (rec.latitude > 0.0f ||",
   "It asks `rec.latitude>0.0f`, and the question whether rec.latitude is set is `rec.latitude!=0.0f`."},
  {"signal bars saved only above zero, which leaves out a report of zero bars", "if (rec.bars >= 0) obj[\"b\"] = rec.bars;",
   "if (rec.bars > 0) obj[\"b\"] = rec.bars;",
   "It asks `rec.bars>0`, and the question whether rec.bars is set is `rec.bars>=0`. While it is not set, the field holds "
   "-1: not known. 0 bars is a report."},
  {"the hash takes signal bars for known only above zero", "h.flag(rec.bars >= 0);", "h.flag(rec.bars > 0);",
   "modelKeyHash() is to read rec.bars only as known or not, as `h.flag(rec.bars>=0);` and nowhere else"},
  {"a text asked for as a flag is, which is true of every array", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label) obj[\"n\"] = rec.label;",
   "It asks `rec.label`, and the question whether rec.label is set is `rec.label[0]!='\\0'`. While it is not set, the field "
   "holds an empty text."},
  {"a supply voltage asked for as signal bars are", "if (rec.volts > 0.0f) {", "if (rec.volts >= 0) {",
   "It asks `rec.volts>=0`, and the question whether rec.volts is set is `rec.volts>0.0f`."},
  {"a field's question spelled with another constant", "if (rec.volts > 0.0f) {", "if (rec.volts > 0.0) {",
   "It asks `rec.volts>0.0`, and the question whether rec.volts is set is `rec.volts>0.0f`."},
  {"a condition on a field for which no question is named", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    if (rec.owner[0] != '\\0') obj[\"o\"] = rec.owner;",
   "It asks `rec.owner[0]!='\\0'`, and flash_save_fields_test.cpp names no question for whether rec.owner is set."},
  // A write that its condition could leave undone while the field is set
  {"a write under a condition that asks for another field", "obj[\"a\"] = rec.alarmActive;",
   "if (rec.level > 0.0f) obj[\"a\"] = rec.alarmActive;",
   "saveModel() writes rec.alarmActive only while `if(rec.level>0.0f)` holds"},
  {"a write moved into the block of another field", "obj[\"a\"] = rec.alarmActive;\n    if (rec.volts > 0.0f) {\n",
   "if (rec.volts > 0.0f) {\n      obj[\"a\"] = rec.alarmActive;\n",
   "saveModel() writes rec.alarmActive only while `if(rec.volts>0.0f)` holds"},
  {"a field written only while it is not set", "if (rec.volts > 0.0f) {", "if (!rec.volts) {",
   "Its part `!rec.volts` does not begin with a field of the record, as `rec.field`."},
  {"a flag's condition turned round", "if (rec.removalPending) {", "if (!rec.removalPending) {",
   "Its part `!rec.removalPending` does not begin with a field of the record, as `rec.field`."},
  {"a field that is saved with another, under a third one's condition", "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n    }",
   "    }\n    if (rec.level > 0.0f) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "saveModel() writes rec.voltsEpoch only while `if(rec.level>0.0f)` holds, in line 58 (the condition is in line 58), and "
   "that condition does not ask whether rec.voltsEpoch is set, nor for all that flash_save_fields_test.cpp names as saved "
   "with it (rec.volts): it leaves out rec.volts. This test counts"},
  {"inside a field's own condition, a second one that asks for another field", "obj[\"v\"] = rec.volts;",
   "if (rec.alarmActive) obj[\"v\"] = rec.volts;", "saveModel() writes rec.volts only while `if(rec.alarmActive)` holds"},
  {"a field's own condition inside one that asks for another field", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.alarmActive) {\n      if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;\n    }",
   "saveModel() writes rec.label only while `if(rec.alarmActive)` holds"},
  {"a flag saved inside another field's block",
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n    }\n    if (rec.removalPending) {\n      obj[\"rp\"] = true;\n    }",
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n      if (rec.removalPending) {\n        obj[\"rp\"] = true;\n      }\n    }",
   "saveModel() saves the flag rec.removalPending only while `if(rec.volts>0.0f)` holds"},
  {"a flag saved after another condition's else",
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n    }\n    if (rec.removalPending) {",
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n    } else if (rec.removalPending) {",
   "saveModel() saves the flag rec.removalPending after an `else`"},
  // A field that is saved with two others, which make up one thing that is known while either
  // is set: a condition that leaves one of the two out
  {"a place's time under the latitude's question alone, inside the place's block: left out for a place on the equator",
   "      obj[\"pe\"] = (uint32_t)rec.placeEpoch;", "      if (rec.latitude != 0.0f) obj[\"pe\"] = (uint32_t)rec.placeEpoch;",
   "saveModel() writes rec.placeEpoch only while `if(rec.latitude!=0.0f)` holds, in line 65 (the condition is in line 65), "
   "and that condition does not ask whether rec.placeEpoch is set, nor for all that flash_save_fields_test.cpp names as "
   "saved with it (rec.latitude, rec.longitude): it leaves out rec.longitude. This test counts"},
  {"a place's time under the longitude's question alone: left out for a place on the meridian of Greenwich",
   "      obj[\"pe\"] = (uint32_t)rec.placeEpoch;", "      if (rec.longitude != 0.0f) obj[\"pe\"] = (uint32_t)rec.placeEpoch;",
   "saveModel() writes rec.placeEpoch only while `if(rec.longitude!=0.0f)` holds, in line 65 (the condition is in line 65), "
   "and that condition does not ask whether rec.placeEpoch is set, nor for all that flash_save_fields_test.cpp names as "
   "saved with it (rec.latitude, rec.longitude): it leaves out rec.latitude. This test counts"},
  {"a place's time in a block of its own, which asks for the latitude alone", "      obj[\"pe\"] = (uint32_t)rec.placeEpoch;\n    }",
   "    }\n    if (rec.latitude != 0.0f) obj[\"pe\"] = (uint32_t)rec.placeEpoch;",
   "saveModel() writes rec.placeEpoch only while `if(rec.latitude!=0.0f)` holds, in line 66 (the condition is in line 66), "
   "and that condition does not ask whether rec.placeEpoch is set, nor for all that"},
  {"the place's block asks for the latitude alone: the longitude is left out on the equator",
   "if (rec.latitude != 0.0f || rec.longitude != 0.0f) {", "if (rec.latitude != 0.0f) {",
   "saveModel() writes rec.longitude only while `if(rec.latitude!=0.0f)` holds, in line 64 (the condition is in line 62), "
   "and that condition does not ask whether rec.longitude is set. This test counts"},
  {"the place's block asks for the latitude alone: the place's time is left out with the longitude",
   "if (rec.latitude != 0.0f || rec.longitude != 0.0f) {", "if (rec.latitude != 0.0f) {",
   "saveModel() writes rec.placeEpoch only while `if(rec.latitude!=0.0f)` holds, in line 65 (the condition is in line 62), "
   "and that condition does not ask whether rec.placeEpoch is set, nor for all that"},
  {"a place's time under a condition that asks for the latitude and for a field that is no part of the place",
   "      obj[\"pe\"] = (uint32_t)rec.placeEpoch;",
   "      if (rec.latitude != 0.0f || rec.volts > 0.0f) obj[\"pe\"] = (uint32_t)rec.placeEpoch;",
   "saveModel() writes rec.placeEpoch only while `if(rec.latitude!=0.0f||rec.volts>0.0f)` holds, in line 65 (the condition "
   "is in line 65), and that condition does not ask whether rec.placeEpoch is set, nor for all that "
   "flash_save_fields_test.cpp names as saved with it (rec.latitude, rec.longitude): it leaves out rec.longitude."},
  // A condition that asks for more than what the field under it is saved with, and none that
  // asks for just that: the model and the list no longer say the same of the field
  {"a block's condition that asks for a second field as well, around a field that is saved with the first alone",
   "if (rec.volts > 0.0f) {", "if (rec.volts > 0.0f || rec.level > 0.0f) {",
   "saveModel() writes rec.voltsEpoch under a condition that asks for more than flash_save_fields_test.cpp names as saved "
   "with that field (rec.volts), in line 57: `if(rec.volts>0.0f||rec.level>0.0f)` in line 55 asks for rec.level as well. No "
   "condition around it asks for just what is named, so the sketch and the test do not say the same of rec.voltsEpoch, and"},
  {"the place's block asks for a field that is no part of the place as well", "|| rec.longitude != 0.0f) {",
   "|| rec.longitude != 0.0f || rec.volts > 0.0f) {",
   "saveModel() writes rec.placeEpoch under a condition that asks for more than flash_save_fields_test.cpp names as saved "
   "with that field (rec.latitude, rec.longitude), in line 65: "
   "`if(rec.latitude!=0.0f||rec.longitude!=0.0f||rec.volts>0.0f)` in line 62 asks for rec.volts as well. No condition"},
  {"two conditions around a write, and each asks for more than what the field is saved with",
   "if (rec.volts > 0.0f) {\n      obj[\"v\"] = rec.volts;\n      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.volts > 0.0f || rec.level > 0.0f) {\n      obj[\"v\"] = rec.volts;\n"
   "      if (rec.volts > 0.0f || rec.bars >= 0 || rec.alarmActive) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "with that field (rec.volts), in line 57: `if(rec.volts>0.0f||rec.level>0.0f)` in line 55 asks for rec.level as well, "
   "and `if(rec.volts>0.0f||rec.bars>=0||rec.alarmActive)` in line 57 asks for rec.alarmActive, rec.bars as well. No "
   "condition"},
  {"a field under its own question, inside a block that asks for more than what the field is saved with",
   "if (rec.volts > 0.0f) {\n      obj[\"v\"] = rec.volts;\n      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.volts > 0.0f || rec.level > 0.0f) {\n      obj[\"v\"] = rec.volts;\n"
   "      if (rec.voltsEpoch > 0.0) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "with that field (rec.volts), in line 57: `if(rec.volts>0.0f||rec.level>0.0f)` in line 55 asks for rec.level as well. No "
   "condition"},
  // A flag that its condition alone saves, and no write is done whenever the condition holds
  {"a flag whose only write stands under a further condition", "      obj[\"rp\"] = true;\n",
   "      if (rec.volts > 0.0f) obj[\"rp\"] = true;\n",
   "saveModel() saves the flag rec.removalPending by `if(rec.removalPending)` alone"},
  {"a flag whose only write stands after its else", "if (rec.removalPending) {\n      obj[\"rp\"] = true;\n    }",
   "if (rec.removalPending) {\n    } else {\n      obj[\"rp\"] = true;\n    }",
   "saveModel() saves the flag rec.removalPending by `if(rec.removalPending)` alone"},
  // A key that is not spelled plainly
  {"a key spelled with an escape, after the same key spelled plainly", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"\\x6e\"] = \"\";", "saveModel() writes obj[\"\\x6e\"], in line"},
  {"a key spelled with an octal escape", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"\\156\"] = \"\";",
   "saveModel() writes obj[\"\\156\"], in line"},
  {"a key spelled with a universal character name", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"\\u006e\"] = \"\";", "saveModel() writes obj[\"\\u006e\"], in line"},
  {"an empty key", "obj[\"l\"] = rec.level;", "obj[\"\"] = rec.level;", "saveModel() writes obj[\"\"], in line"},
  {"a key of two literals side by side", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[\"\" \"n\"] = \"\";",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a key with a prefix", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[u8\"n\"] = \"\";",
   "saveModel() has a statement in its loop that this test does not read"},
  {"a key that is a name", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\n    obj[kLabelKey] = \"\";",
   "saveModel() has a statement in its loop that this test does not read"},
  // A condition under which a write could stay undone
  {"a write under a condition that is never true", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (false) obj[\"n\"] = rec.label;",
   "saveModel() has a condition that this test does not read, in line 52: `if(false)`\n  Its part `false` does not begin "
   "with a field of the record"},
  {"a write under a condition that tests nothing of the record", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (gVerbose) obj[\"n\"] = rec.label;", "Its part `gVerbose` does not begin with a field of the record"},
  {"a write under a set test of something else's field of the same name", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (gSpare.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "Its part `gSpare.label[0]!='\\0'` does not begin with a field of the record"},
  {"a write under a set test with `&& false` after it", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != '\\0' && false) obj[\"n\"] = rec.label;",
   "It asks `rec.label[0]!='\\0'&&false`, and the question whether rec.label is set is `rec.label[0]!='\\0'`."},
  {"two fields' questions with `&&` between them, which leaves out the one while the other is not set",
   "if (rec.volts > 0.0f) {", "if (rec.volts > 0.0f && rec.level > 0.0f) {",
   "It asks `rec.volts>0.0f&&rec.level>0.0f`, and the question whether rec.volts is set is `rec.volts>0.0f`."},
  {"a write under a limit of its own", "if (rec.volts > 0.0f) {", "if (rec.volts > 5.0f) {",
   "It asks `rec.volts>5.0f`, and the question whether rec.volts is set is `rec.volts>0.0f`. While it is not set, the field "
   "holds 0: not known."},
  {"a write under a comparison with another character", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != 'X') obj[\"n\"] = rec.label;",
   "It asks `rec.label[0]!='X'`, and the question whether rec.label is set is `rec.label[0]!='\\0'`."},
  {"a condition in parentheses with a comma", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if ((rec.label[0] != '\\0', false)) obj[\"n\"] = rec.label;",
   "Its part `(rec.label[0]!='\\0',false)` does not begin with a field of the record"},
  {"a condition that ends with `||`", "if (rec.volts > 0.0f) {", "if (rec.volts > 0.0f || ) {",
   "`if(rec.volts>0.0f||)`\n  It has nothing on one side of a `||`."},
  {"a condition with two `||` side by side", "if (rec.volts > 0.0f) {", "if (rec.volts > 0.0f || || rec.level > 0.0f) {",
   "It has nothing on one side of a `||`."},
  {"a field's question turned round", "if (rec.volts > 0.0f) {", "if (!rec.volts > 0.0f) {",
   "Its part `!rec.volts>0.0f` does not begin with a field of the record"},
  {"a write hidden in a condition", "if (rec.volts > 0.0f) {", "if (obj[\"o\"].set(rec.owner)) {",
   "Its part `obj[\"o\"].set(rec.owner)` does not begin with a field of the record"},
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
  {"a loop right after a condition, without braces", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != '\\0') while (false) obj[\"n\"] = rec.label;",
   "saveModel() has something in its loop over the records that this test does not read: a loop, a switch or a jump in line"},
  {"a loop right after an else", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label; else while (false) obj[\"x\"] = 1;",
   "saveModel() has something in its loop over the records that this test does not read: a loop, a switch or a jump in line"},
  {"a condition that the compiler decides", "if (rec.label[0] != '\\0') obj[\"n\"] = rec.label;",
   "if constexpr (sizeof(int) > 8) obj[\"n\"] = rec.label;",
   "saveModel() has something in its loop over the records that this test does not read: an `if` without a condition in "
   "parentheses"},
  {"a loop inside a condition", "obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "for (int k = 0; k < 2; ++k) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "saveModel() has something in its loop over the records that this test does not read"},
  {"a jump in an else", "obj[\"rp\"] = true;\n    }", "obj[\"rp\"] = true;\n    } else {\n      goto done;\n    }",
   "saveModel() has something in its loop over the records that this test does not read"},
  // What a compiler reads another way than this test would
  {"a raw string that holds a quote, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"x\"] = R\"(\")\"; obj[\"o\"] = rec.owner; //\"\n    ;",
   "saveModel() cannot be read by this test"},
  {"a carriage return alone between two statements", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;\r    obj[\"k1\"] = 1;",
   "saveModel() cannot be read by this test: it has a carriage return without a line feed after it"},
  {"a statement that goes on in the next line after a backslash", "obj[\"l\"] = rec.level;", "obj[\"l\"] = \\\n        rec.level;",
   "saveModel() cannot be read by this test: it has a line that goes on in the next one"},
  {"a string that goes on in the next line after a backslash", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"the \\\nlevel\";",
   "saveModel() cannot be read by this test: it has a string or a character literal that does not end on its line"},
  {"a block comment that does not end", "writeModel(doc);\n#endif\n}", "writeModel(doc);  /* the end\n#endif\n}",
   "saveModel() cannot be read by this test: it has a comment that does not end"},
  {"the save function's last brace is missing", "writeModel(doc);\n#endif\n}", "writeModel(doc);\n#endif\n",
   "saveModel() cannot be read by this test: it has no brace that closes it"},
  {"a comment that ends at a carriage return, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  // the level\r    obj[\"o\"] = rec.owner;", "saveModel() cannot be read by this test"},
  {"a comment whose end is split over two lines, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level *\\\n/ obj[\"o\"] = rec.owner;  /* and whose it is */",
   "saveModel() cannot be read by this test"},
  {"a comment whose end is split at a carriage return, and a write after it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level *\\\r/ obj[\"o\"] = rec.owner;  /* and whose it is */",
   "saveModel() cannot be read by this test"},
  {"numbers with a ' between their digits, and a write between them", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"k1\"] = 1'000; obj[\"o\"] = rec.owner; obj[\"k2\"] = 2'000;",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"strings that end with a backslash, and a write between them", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"\\\\\"; obj[\"o\"] = rec.owner; obj[\"r\"] = \"\\\\\";",
   "saves rec.owner, which modelKeyHash() does not read"},
  {"a preprocessor line that ends at a carriage return, and a record's field written after it",
   "  writeModel(doc);\n#endif",
   "#endif\r  doc[0][\"o\"] = gModelRecords[0].owner;\n#ifdef FILESYSTEM_AVAILABLE\n  writeModel(doc);\n#endif",
   "saveModel() cannot be read by this test"},
  {"a preprocessor line that goes on in the next one", "#ifdef FILESYSTEM_AVAILABLE\n  if (gModelCount == 0) {",
   "#if defined(FILESYSTEM_AVAILABLE) && \\\n    defined(MODEL)\n  if (gModelCount == 0) {",
   "saveModel() cannot be read by this test"},
  {"a comment that begins with /*/ on a preprocessor line and goes on", "#ifdef FILESYSTEM_AVAILABLE\n  if (gModelCount == 0) {",
   "#ifdef FILESYSTEM_AVAILABLE /*/ only with\n  a file system */\n  if (gModelCount == 0) {",
   "saveModel() cannot be read by this test: it has a preprocessor line that goes on in the next one, with a comment or a raw "
   "string (line 40)"},
  {"a comment that begins on a preprocessor line and goes on", "#ifdef FILESYSTEM_AVAILABLE\n  if (gModelCount == 0) {",
   "#ifdef FILESYSTEM_AVAILABLE /* only with\n  a file system */\n  if (gModelCount == 0) {",
   "saveModel() cannot be read by this test: it has a preprocessor line that goes on in the next one, with a comment or a raw "
   "string (line 40)"},
  {"braces written as digraphs", "if (rec.removalPending) {\n      obj[\"rp\"] = true;\n    }",
   "if (rec.removalPending) <%\n      obj[\"rp\"] = true;\n    %>", "saveModel() cannot be read by this test"},
  {"a block comment that goes on in the next line after a backslash, with no `*` before it", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level, and \\\n       whose it is */",
   "saveModel() cannot be read by this test: it has a comment with a backslash at the end of a line (line 53)"},
  {"an opening bracket written as a digraph, outside of the loop", "JsonDocument doc;",
   "JsonDocument doc;\n  char note<:4] = \"\";", "saveModel() cannot be read by this test: it has a digraph (line 45)"},
  {"a closing bracket written as a digraph, outside of the loop", "JsonDocument doc;",
   "JsonDocument doc;\n  char note[4:> = \"\";", "saveModel() cannot be read by this test: it has a digraph (line 45)"},
  {"a key spelled with a trigraph, which is a backslash to some compilers", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"?\?/x6e\"] = \"\";",
   "saveModel() cannot be read by this test: it has a trigraph (`?\?` and a third character, which a compiler may read as one "
   "other character) (line 54)"},
  {"a comment that ends with a trigraph, and takes the next line with it for some compilers", "h.flag(rec.alarmActive);",
   "// the alarm ?\?/\n    h.flag(rec.alarmActive);", "modelKeyHash() cannot be read by this test: it has a trigraph"},
  {"a string that ends with a trigraph for a bracket", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"what?\?)\";",
   "saveModel() cannot be read by this test: it has a trigraph"},
  // Fields and records out of the test's sight
  {"the record is taken from another array", "gModelRecords[i];\n    if (rec.clientUid[0] == '\\0') continue;\n",
   "gSpareRecords[i];\n    if (rec.clientUid[0] == '\\0') continue;\n", "saveModel() no longer gets its record as"},
  {"the record handed to another function, in the save function", "obj[\"l\"] = rec.level;", "writeLevel(obj, rec);",
   "saveModel() uses `rec` other than as rec.field"},
  {"the record handed to another function, first of two", "obj[\"l\"] = rec.level;", "writeLevel(rec, obj);",
   "saveModel() uses `rec` other than as rec.field"},
  {"the record handed to another function, in the hash", "h.text(rec.label);", "hashNames(h, rec);",
   "modelKeyHash() uses `rec` other than as rec.field"},
  {"a field through a pointer", "obj[\"l\"] = rec.level;", "obj[\"l\"] = (&rec)->level;",
   "saveModel() uses `rec` other than as rec.field"},
  {"a member of something else that has the record's name", "obj[\"l\"] = rec.level;", "obj[\"l\"] = gSpare.rec.level;",
   "saveModel() uses `rec` other than as rec.field"},
  {"a member of something else, through a pointer", "obj[\"l\"] = rec.level;", "obj[\"l\"] = gSpare->rec.level;",
   "saveModel() uses `rec` other than as rec.field"},
  {"a member of a namespace or a class", "obj[\"l\"] = rec.level;", "obj[\"l\"] = Spare::rec.level;",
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
  {"the record's struct has something the reading refuses", "char label[24];",
   "char label[24];  // the name \\\n  bool level;", "`struct ModelRecord` cannot be read by this test"},
  {"the record's struct has a function, and two numbers declared in one line after it", "bool muted;",
   "bool isMuted() const { return muted; }\n  float muted, removalPending2;", "`struct ModelRecord` has more than plain members"},
  {"the record's struct declares a function", "bool muted;", "bool muted;\n  bool isMuted() const;",
   "`struct ModelRecord` has more than plain members"},
  {"the record's struct has a member with a first value in braces", "bool muted;", "bool muted{false};",
   "`struct ModelRecord` has more than plain members"},
  {"a flag that became a number, declared second in a line with a first value", "bool alarmActive;",
   "uint8_t spare = 0, alarmActive = 0;", "modelKeyHash() reads rec.alarmActive with h.flag()"},
  {"a flag that became a number, and that another flag's first value names between brackets", "bool alarmActive;",
   "uint8_t alarmActive;\n  bool spare = kTable[0, alarmActive = 1];",
   "`struct ModelRecord` has a declaration that this test does not read, in line 8: `bool spare = kTable[0, "
   "alarmActive = 1];`"},
  {"a flag that became a number, and that another flag's first value names after a comma: one compiler ends the "
   "declaration there and takes the name for a `bool`, another reads on",
   "bool alarmActive;", "float alarmActive;\n  bool spare = true ? alarmActive = 1.0f, alarmActive = 2.0f : false;",
   "`struct ModelRecord` has a declaration that this test does not read, in line 8: `bool spare = true ? "
   "alarmActive = 1.0f, alarmActive = 2.0f : false;`"},
  {"a flag with a first value of two tokens", "bool muted;", "bool muted = !true;",
   "`struct ModelRecord` has a declaration that this test does not read, in line 15: `bool muted = !true;"},
  {"a flag with a first value that is a character", "bool muted;", "bool muted = 'y';",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a pointer to a flag", "bool alarmActive;", "bool *alarmActive;",
   "`struct ModelRecord` has a declaration that this test does not read, in line 7: `bool *alarmActive;`"},
  {"a flag after a pointer, in one line", "bool muted;", "bool *spare, muted;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a flag as a bit field", "bool muted;", "bool muted : 1;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a qualifier after `bool`", "bool muted;", "bool const muted = false;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a comma with no name after it", "bool muted;", "bool muted, ;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a `bool` that declares nothing", "bool muted;", "bool ;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"an array of flags whose bracket does not close", "bool muted;", "bool muted[2;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"a first value with nothing after the `=`", "bool muted;", "bool muted =;",
   "`struct ModelRecord` has a declaration that this test does not read"},
  {"the record's struct lets the preprocessor choose a member's type", "bool removalPending;",
   "#ifdef MODEL_WIDE\n  uint8_t removalPending;\n#else\n  bool removalPending;\n#endif",
   "`struct ModelRecord` has more than plain members"},
  // A type's name that is given another meaning inside the struct: the kinds of its members
  // are taken from the names of their types
  {"an alias in the record's struct that gives a number's name to a text", "uint8_t kind;",
   "using uint8_t = char[4];\n  uint8_t kind;", "`struct ModelRecord` has `using` in line 5: `using uint8_t = char[4];`"},
  {"the same alias as the struct's first declaration", "char clientUid[48];",
   "using uint8_t = char[4];\n  char clientUid[48];",
   "`struct ModelRecord` has `using` in line 3: `using uint8_t = char[4];`"},
  {"an alias by a name of its own as the struct's last declaration", "double readingEpoch;",
   "double readingEpoch;\n  typedef double Stamp;", "`struct ModelRecord` has `typedef` in line 20: `typedef double Stamp;`"},
  {"the same with `typedef`", "uint8_t kind;", "typedef char uint8_t[4];\n  uint8_t kind;",
   "`struct ModelRecord` has `typedef` in line 5: `typedef char uint8_t[4];`"},
  {"`typedef` after the type's name, and a member of the alias in the same line", "uint8_t kind;",
   "char typedef uint8_t[4]; uint8_t kind;",
   "`struct ModelRecord` has `typedef` in line 5: `char typedef uint8_t[4]; uint8_t kind;"},
  {"an enum without braces by a number's name", "uint8_t kind;", "enum uint8_t : bool;\n  uint8_t kind;",
   "`struct ModelRecord` has `enum` in line 5: `enum uint8_t : bool;`"},
  {"an alias for every type by a number's name", "uint8_t kind;",
   "template <typename T> using uint8_t = T[4];\n  uint8_t<char> kind;",
   "`struct ModelRecord` has `typename` in line 5: `template <typename T> using uint8_t = T[4];`"},
  {"a struct that the record's struct declares", "bool muted;", "struct Spare;\n  bool muted;",
   "`struct ModelRecord` has `struct` in line 15: `struct Spare;`"},
  {"a class that the record's struct declares, behind `friend`", "bool muted;", "friend class ModelReader;\n  bool muted;",
   "`struct ModelRecord` has `class` in line 15: `friend class ModelReader;`"},
  {"a union that the record's struct declares", "bool muted;", "union Spare;\n  bool muted;",
   "`struct ModelRecord` has `union` in line 15: `union Spare;`"},
  {"a member template with a type parameter by a number's name: it holds for that declaration alone, and the test does "
   "not work that out",
   "bool muted;", "template <typename uint8_t> static uint8_t zero;\n  bool muted;",
   "`struct ModelRecord` has `typename` in line 15: `template <typename uint8_t> static uint8_t zero;`"},
  {"an alias by a name of its own in the record's struct, and a member of it that is not saved: the test does not work "
   "out which name an alias gives",
   "bool muted;", "using Stamp = double;\n  Stamp madeAt;\n  bool muted;",
   "`struct ModelRecord` has `using` in line 15: `using Stamp = double;`"},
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
  // A type's name that is given another meaning inside a function: the lines of its loop are
  // read by their words
  {"an alias in the save function that gives the cast's type another meaning", "  JsonDocument doc;\n",
   "  using uint32_t = double;\n  JsonDocument doc;\n", "saveModel() has `using` in line 44: `using uint32_t = double;`"},
  {"the same with `typedef`", "  JsonDocument doc;\n", "  typedef double uint32_t;\n  JsonDocument doc;\n",
   "saveModel() has `typedef` in line 44: `typedef double uint32_t;`"},
  {"a namespace's type brought into the save function by the cast's name", "  JsonDocument doc;\n",
   "  using wide::uint32_t;\n  JsonDocument doc;\n", "saveModel() has `using` in line 44: `using wide::uint32_t;`"},
  {"a struct by the cast's name in the save function", "  JsonDocument doc;\n",
   "  struct uint32_t {\n    double seconds;\n    uint32_t(double d) : seconds(d) {}\n"
   "    operator double() const { return seconds; }\n  };\n  JsonDocument doc;\n",
   "saveModel() has `struct` in line 44: `struct uint32_t {`"},
  {"an enum by the cast's name in the save function", "  JsonDocument doc;\n",
   "  enum uint32_t : bool { kNo, kYes };\n  JsonDocument doc;\n",
   "saveModel() has `enum` in line 44: `enum uint32_t : bool { kNo, kYes };`"},
  {"a lambda with a type parameter by the cast's name in the save function", "  JsonDocument doc;\n",
   "  auto whole = [&]<typename uint32_t = double>(double d) { return (uint32_t)d; };\n  JsonDocument doc;\n",
   "saveModel() has `typename` in line 44: `auto whole = [&]<typename uint32_t = double>(double d) { return (uint32_t)d; };`"},
  {"a class that the save function declares", "  JsonDocument doc;\n", "  class Spare;\n  JsonDocument doc;\n",
   "saveModel() has `class` in line 44: `class Spare;`"},
  {"a union that the save function declares", "  JsonDocument doc;\n", "  union Spare;\n  JsonDocument doc;\n",
   "saveModel() has `union` in line 44: `union Spare;`"},
  {"an alias in the save function after its loop: the test does not work out from where to where a declaration holds",
   "  writeModel(doc);\n", "  using Count = uint8_t;\n  writeModel(doc);\n",
   "saveModel() has `using` in line 70: `using Count = uint8_t;`"},
  {"an alias in the save function's loop", "obj[\"l\"] = rec.level;", "typedef float Level;\n    obj[\"l\"] = rec.level;",
   "saveModel() has `typedef` in line 53: `typedef float Level;`"},
  {"an alias in the hash", "flashsave::Hash h;", "using uint32_t = double;\n  flashsave::Hash h;",
   "modelKeyHash() has `using` in line 23: `using uint32_t = double;`"},

  // A text read by all its bytes, and what is no text read as one
  {"a text read by all the bytes of its array", "h.text(rec.label);", "h.number(rec.label);",
   "modelKeyHash() reads rec.label with h.number(), in line 28, and `struct ModelRecord` declares label as a text (`char "
   "label[N]`). h.number() reads every byte of the array, and saveModel() writes the text up to its first zero byte"},
  {"a number read as a text", "h.number(rec.latitude);", "h.text(rec.latitude);",
   "modelKeyHash() reads rec.latitude with h.text(), in line 31, which reads bytes up to the first zero byte, and `struct "
   "ModelRecord` does not declare latitude as a text (`char latitude[N]`) in a way that this test reads"},
  {"a flag read as a text", "h.flag(rec.alarmActive);", "h.text(rec.alarmActive);",
   "modelKeyHash() reads rec.alarmActive with h.text(), in line 29"},

  // A definition's first line, and where it stands
  {"a copy of the save function inside `#if 0`, beside the one in use", "static void saveModel() {",
   "#if 0\nstatic void saveModel() {\n}\n#endif\nstatic void saveModel() {", "2 definitions of saveModel()"},
  {"the save function's first line opens a namespace before it", "static void saveModel() {",
   "static bool gOld; namespace old { static void saveModel() {", "0 definitions of saveModel()"},
  {"the save function's first line defines another function before it", "static void saveModel() {",
   "static void resetModel() { } static void saveModel() {", "0 definitions of saveModel()"},
  {"the save function's first line opens a struct before it", "static void saveModel() {",
   "static struct ModelAsItWas { static void saveModel() {", "0 definitions of saveModel()"},
  {"the save function's first line names the function of a namespace", "static void saveModel() {",
   "static void old:: saveModel() {", "0 definitions of saveModel()"},
  {"the hash's first line names the function of a struct of a namespace", "static uint32_t modelKeyHash() {",
   "static uint32_t old::Model ::\tmodelKeyHash() {", "0 definitions of modelKeyHash()"},
  {"the save function's first line has an attribute with parentheses", "static void saveModel() {",
   "static void __attribute__((noinline)) saveModel() {", "0 definitions of saveModel()"},
  {"the save function's closing brace inside a `#if` block that begins in it", "  writeModel(doc);\n#endif\n}",
   "  writeModel(doc);\n}\n#else\n}\n#endif",
   "saveModel() cannot be read by this test: it has its closing brace inside the `#if` block that begins in line 40"},
  {"a `#if` block in the save function with a part that leaves a brace open", "  writeModel(doc);\n#endif\n}",
   "#if 0\n  {\n#endif\n  writeModel(doc);\n#if 0\n  }\n#endif\n#endif\n}",
   "saveModel() cannot be read by this test: it has the `#if` block of line 70, which has no `#else` and does not close "
   "just the braces it opens (line 72)"},
  {"a `#` in the save function that begins no preprocessor line, after a comment over two lines", "  JsonDocument doc;",
   "  JsonDocument doc; /*\n*/ #define MODEL_OLD",
   "saveModel() cannot be read by this test: it has a `#` that begins its line and no preprocessor line, after a comment "
   "that began behind code (line 45)"},

  // What the sketch may not have before a definition: from there on the test cannot tell what is code
  {"a closing brace too many before the save function", "static void saveModel() {", "}\nstatic void saveModel() {",
   "the sketch has a closing brace with no brace open (line 39), and up to there this test found no definition of saveModel()"},
  {"`#endif` with no `#if` before the save function", "static void saveModel() {", "#endif\nstatic void saveModel() {",
   "the sketch has `#endif` with no `#if` open (line 39), and up to there this test found no definition of saveModel()"},
  {"`#else` with no `#if` before the save function", "static void saveModel() {", "#else\nstatic void saveModel() {",
   "the sketch has `#else` with no `#if` open (line 39)"},
  {"notes right before the save function, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  the model's save function;\n#endif\nstatic void saveModel() {",
   "saveModel() is defined in line 42 after the code in line 40, which does not end a declaration (with `;` or `}`)"},
  {"a line comment that goes on in the save function's first line", "static void saveModel() {",
   "// as it was: \\\nstatic void saveModel() {",
   "the sketch has a comment that goes on in the next line, with a backslash at its end (line 39), and up to there "
   "this test found no definition of saveModel()"},
  {"a line comment that goes on in the save function's first line, with blanks after the backslash",
   "static void saveModel() {", "// as it was: \\ \t\nstatic void saveModel() {",
   "the sketch has a comment that goes on in the next line, with a backslash at its end (line 39)"},
  {"a line comment that ends with the trigraph for a backslash", "static void saveModel() {",
   "// as it was: ?\?/\nstatic void saveModel() {",
   "the sketch has a trigraph (`?\?` and a third character, which a compiler may read as one other character) (line 39), "
   "and up to there this test found no definition of saveModel()"},
  {"a block comment that holds the trigraph for a backslash", "static void saveModel() {",
   "/* as it was *?\?/\n/\nstatic void saveModel() {\n*/\nstatic void saveModel() {", "the sketch has a trigraph"},
  {"a string that holds the trigraph for a backslash before its quote", "static void saveModel() {",
   "static const char kOld[] = \"as it was ?\?/\";\nstatic void saveModel() {", "the sketch has a trigraph"},
  {"a character literal whose quote is part of a trigraph", "static void saveModel() {",
   "static const int kOld = '?\?';\nstatic void saveModel() {", "the sketch has a trigraph"},
  {"a preprocessor line that goes on in the save function's first line", "static void saveModel() {",
   "#define MODEL_OLD \\\nstatic void saveModel() {",
   "the sketch has a closing brace with no brace open (line 73), and up to there this test found no definition of "
   "saveModel()"},
  {"a preprocessor line that goes on over two lines, the save function's first line the last of them",
   "static void saveModel() {", "#define MODEL_OLD(x) \\\r\n  do { \\\nstatic void saveModel() {",
   "the sketch has a closing brace with no brace open (line 74), and up to there this test found no definition of "
   "saveModel()"},
  {"a preprocessor line that goes on with blanks after its backslash", "static void saveModel() {",
   "#define MODEL_OLD \\ \nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 39), and up to there this test "
   "found no definition of saveModel()"},
  {"a preprocessor line that goes on with no blank before its backslash", "static void saveModel() {",
   "#define MODEL_OLD sta\\\ntic void saveModel() {\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 39)"},
  {"a preprocessor line whose name stands in its second line", "static void saveModel() {",
   "# \\\nif 0\nstatic void saveModel() {\n}\n#endif\nstatic void\nsaveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 39)"},
  {"a line of code that goes on in the next one", "static void saveModel() {",
   "static const int kOld = 1 + \\\n    2;\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 39)"},
  {"a string that goes on in the save function's first line", "static void saveModel() {",
   "static const char kOld[] = \"as it was \\\nstatic void saveModel() {\";\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 39)"},
  {"a `$` in the code before the save function", "static void saveModel() {", "static int gOld$R = 0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39), and up to there "
   "this test found no definition of saveModel()"},
  {"an `@` in the code before the save function", "static void saveModel() {", "static int gOld = @0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a backquote in the code before the save function", "static void saveModel() {",
   "static int gOld = `0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a backslash in the code before the save function", "static void saveModel() {",
   "static int gOld\\u00e9 = 0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a character that is not ASCII in the code before the save function", "static void saveModel() {",
   "static int gOld\xc3\xa9 = 0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a DEL character in the code before the save function", "static void saveModel() {",
   "static int gOld = \x7f 0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a control character in the code before the save function", "static void saveModel() {",
   "static int gOld = \x01 0;\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39)"},
  {"a carriage return alone in a block comment before the save function", "static void saveModel() {",
   "/* as it was:\r*/\nstatic void saveModel() {",
   "the sketch has a carriage return without a line feed after it (line 39), and up to there this test found no "
   "definition of saveModel()"},
  {"a carriage return alone in a raw string before the save function", "static void saveModel() {",
   "static const char kOld[] = R\"OLD(as it was:\r)OLD\";\nstatic void saveModel() {",
   "the sketch has a carriage return without a line feed after it (line 39)"},
  {"a value that the preprocessor chooses right before the save function", "static void saveModel() {",
   "static const int kOld =\n#ifdef MODEL_WIDE\n    2;\n#else\n    1;\n#endif\nstatic void saveModel() {",
   "saveModel() is defined in line 45 after the preprocessor's choice in line 40, which stands in the middle of a "
   "declaration (after code that does not end with `;` or `}`)"},
  {"the save function as a template, when the preprocessor takes a part before it", "static void saveModel() {",
   "#ifdef MODEL_AS_TEMPLATE\ntemplate <typename T>\n#endif\nstatic void saveModel() {",
   "saveModel() is defined in line 42 after the code in line 40, which does not end a declaration (with `;` or `}`)"},

  {"a raw string right behind a string's second quote, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  \"as it was:\"R\"OLD(the model's save function)OLD\";\n#endif\nstatic void saveModel() {",
   "the sketch has a raw string right after the closing quote of another literal (a compiler can take its `R` for the"
   " end of the first one, and then it is no raw string) (line 40), and up to there this test found no definition of "
   "saveModel()"},
  {"a raw string with a prefix right behind a character literal's second quote", "static void saveModel() {",
   "#if 0\n  'y'u8R\"(as it was)\";\n#endif\nstatic void saveModel() {",
   "the sketch has a raw string right after the closing quote of another literal"},
  {"a raw string right behind another raw string's second quote", "static void saveModel() {",
   "static const char kTwo[] = R\"(one)\"R\"(two)\";\nstatic void saveModel() {",
   "the sketch has a raw string right after the closing quote of another literal (a compiler can take its `R` for the"
   " end of the first one, and then it is no raw string) (line 39)"},
  {"a raw string right behind the second quote of a file's name", "static void saveModel() {",
   "#if __has_include(\"model.h\"R\"(x)\")\n#endif\nstatic void saveModel() {",
   "the sketch has a raw string right after the closing quote of another literal"},
  {"a `#include` line whose file's name holds `//`", "static void saveModel() {",
   "#include <model//old.h>\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39), and up to there this test fou"
   "nd no definition of saveModel()"},
  {"a `#include` line whose file's name holds a quote", "static void saveModel() {",
   "#include <model\"old.h>\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"a `#include` line whose file's name holds a backslash", "static void saveModel() {",
   "#include \"model\\old.h\"\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"a `#include` line that names its file through a macro", "static void saveModel() {",
   "#include MODEL_HEADER\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"a `#include` line with a comment before the file's name", "static void saveModel() {",
   "#include /* the model */ <model.h>\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"a `#include` line with no file's name", "static void saveModel() {",
   "#include\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"an `#include_next` line whose file's name holds a blank", "static void saveModel() {",
   "#  include_next <model old.h>\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"an `#import` line whose file's name is empty", "static void saveModel() {",
   "#import \"\"\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"an `#embed` line whose file's name holds `//`, in a part that the preprocessor leaves out",
   "static void saveModel() {",
   "#if 0\n#embed <model//old.bin>\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 40)"},
  {"a `#include` line with more after the file's name", "static void saveModel() {",
   "#include \"model.h\" extern\nstatic void saveModel() {",
   "the sketch has a `#include` line with more in it than the file's name and a comment (line 39), and up to there th"
   "is test found no definition of saveModel()"},
  {"a `#include` line that goes on in the next one", "static void saveModel() {",
   "#include <model.h> \\\n\nstatic void saveModel() {",
   "the sketch has a `#include` line with more in it than the file's name and a comment (line 39)"},
  {"a `#include` line with a second file's name", "static void saveModel() {",
   "#include <model.h> <old.h>\nstatic void saveModel() {",
   "the sketch has a `#include` line with more in it than the file's name and a comment (line 39)"},
  {"`__has_include` with a file's name that holds `//`", "static void saveModel() {",
   "#if __has_include(<model//old.h>)\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"`__has_include` with a file's name that holds `/*`", "static void saveModel() {",
   "#if __has_include(<model/*old.h>)\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"`__has_include` with a comment before the file's name", "static void saveModel() {",
   "#if __has_include( /* the model */ <model.h>)\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include` with a string of another kind", "static void saveModel() {",
   "#if __has_include(u8\"model.h\")\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include` with a character literal", "static void saveModel() {",
   "#if __has_include('m')\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include` whose file's name stands in the next line", "static void saveModel() {",
   "#if __has_include( \\\n    <model.h>)\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include` without a parenthesis, and a file's name that holds a quote", "static void saveModel() {",
   "#if __has_include <model\"old.h>\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include_next` with a backslash in the file's name", "static void saveModel() {",
   "#if __has_include_next(\"model\\old.h\")\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"`__has_include` outside of a preprocessor line", "static void saveModel() {",
   "static const bool kHas = __has_include(<model.h>);\nstatic void saveModel() {",
   "the sketch has `__has_include` or the like outside of a preprocessor line (a compiler takes what follows it for a "
   "file's name, also in the next line) (line 39), and up to there this test found no definition of saveModel()"},
  {"`__has_embed` at a line's end, outside of a preprocessor line", "static void saveModel() {",
   "#if 0\n  see __has_embed\n  ;\n#endif\nstatic void saveModel() {",
   "the sketch has `__has_include` or the like outside of a preprocessor line"},
  {"a backslash that ends the sketch's first line, with nothing before it", "\nstruct ModelRecord {",
   "\\\nstruct ModelRecord {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 1), and up to there this t"
   "est found no line `struct ModelRecord {`."},
  {"what would be a closing brace, spelled as a trigraph", "static void saveModel() {",
   "namespace old {\n?\?>\nstatic void saveModel() {",
   "the sketch has a trigraph"},
  {"a `#include` line whose file's name begins with a quote", "static void saveModel() {",
   "#include <\"model.h>\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"`__has_include` without a parenthesis, and a file's name that holds `//`", "static void saveModel() {",
   "#if __has_include <model//old.h>\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"`__has_include` with a character literal of a wide type", "static void saveModel() {",
   "#if __has_include(L'm')\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"`__has_include` with a line comment where the file's name is due", "static void saveModel() {",
   "#if __has_include( // the model\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not `<name>` or `\"name\"`, of letters, digits, `_`, `.`, `+"
   "`, `-` and single `/` (a compiler reads such a name by rules of its own) (line 39)"},
  {"a line that goes on after a string and a `#`, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  \"as it was\" #define OLD \\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"a line that goes on after a number and a `#`, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  1 #define OLD \\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"a line that goes on after `##` and a `#`, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n## #define OLD \\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"a line that goes on after a `;` and a `#`, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  ; #define OLD \\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"the save function's first line makes it a template", "static void saveModel() {",
   "template <typename T> void saveModel() {",
   "0 definitions of saveModel()"},
  {"a string that ends its line with a backslash and a blank after it, in a part that the preprocessor leaves out",
   "static void saveModel() {", "#if 0\n  it said \"no\\ \n  \";\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"a `#include` line with a parenthesis before the file's name, in a part that the preprocessor leaves out",
   "static void saveModel() {", "#if 0\n#include (<model.h>\n#endif\nstatic void saveModel() {",
   "the sketch has the name of a file to include that is not"},
  {"the save function's first line without a type", "static void saveModel() {", "static saveModel() {",
   "0 definitions of saveModel() in its code"},
  {"the record's struct with its first member on its first line", "struct ModelRecord {\n  char clientUid[48];\n",
   "struct ModelRecord { char clientUid[48];\n", "0 lines `struct ModelRecord {` in its code"},
  {"a preprocessor line in the struct after a comment that began behind code", "  bool muted;            // not saved\n",
   "  bool muted; /* not\n  saved */ #define MODEL_MUTED 1\n",
   "`struct ModelRecord` cannot be read by this test: it has a `#` that begins its line and no preprocessor line, aft"
   "er a comment that began behind code (line 16)"},
  {"two parts of a `#if` block in the save function each close a brace, and a second loop stands after the brace that "
   "the test would take for the function's last", "  writeModel(doc);\n#endif\n}\n",
   "  writeModel(doc);\n#endif\n  {\n    {\n#ifdef MODEL_OLD\n    }\n#else\n    }\n#endif\n  }\n  for (uint8_t n = 0; n < gM"
   "odelCount; ++n) {\n    saveOwner(gModelRecords[n].owner);\n  }\n}\n",
   "saveModel() cannot be read by this test: it has braces that more than one part of a `#if` block opens or closes, s"
   "o that this test cannot tell which brace ends it (it counts the braces of every part, and the compiler those of on"
   "e): it took the one in line 79"},
  {"two parts of a `#if` block in the hash each open a brace, and two parts of one in the save function each close on"
   "e: the test would end the hash at the save function's last brace",
   "  return h.value;\n}\n\nstatic void saveModel() {\n#ifdef FILESYSTEM_AVAILABLE\n",
   "#ifdef MODEL_OLD\n  if (gModelCount > 0) {\n#else\n  if (gModelCount != 0) {\n#endif\n    gModelHashed = true;\n  }\n  r"
   "eturn h.value;\n}\n\nstatic void saveModel() {\n  {\n#ifdef MODEL_OLD\n  }\n#else\n  }\n#endif\n#ifdef FILESYSTEM_AVAILA"
   "BLE\n",
   "modelKeyHash() cannot be read by this test: it has braces that more than one part of a `#if` block opens or closes"
   ", so that this test cannot tell which brace ends it (it counts the braces of every part, and the compiler those of"
   " one): it took the one in line 85"},
  {"two parts of a `#if` block in the save function each open a brace that is closed after the block",
   "  if (gModelCount == 0) {\n    return;\n  }\n",
   "#ifdef MODEL_OLD\n  if (gModelCount == 0) {\n#else\n  if (gModelCount < 1) {\n#endif\n    return;\n  }\n",
   "saveModel() cannot be read by this test: it has no brace that closes it"},
  {"a carriage return alone in the save function's first line", "static void saveModel() {",
   "static void \r saveModel() {",
   "the sketch has a carriage return without a line feed after it (line 39), and up to there this test found no defin"
   "ition of saveModel()"},
  {"a `$` in the code before the save function, and a carriage return alone after it", "static void saveModel() {",
   "static int gOld$ = 0; /* \r */\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 39), and up to the"
   "re this test found no definition of saveModel()"},
  {"a string that ends its line with two backslashes", "static void saveModel() {",
   "#if 0\n  \"as it was \\\\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40), and up to there this t"
   "est found no definition of saveModel()"},
  {"a character literal that ends its line with three backslashes", "static void saveModel() {",
   "#if 0\n  'a\\\\\\\n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40)"},
  {"a string that ends its line with four backslashes and a blank", "static void saveModel() {",
   "#if 0\n  \"as it was \\\\\\\\ \n#endif\nstatic void saveModel() {",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 40)"},
  {"the save function's first line as it was, in a macro of several lines, before something that this test does not r"
   "ead", "static void saveModel() {",
   "#define MODEL_AS_IT_WAS \\\nstatic void saveModel() { \\\n  int gOld@; \\\n}\nstatic void saveModel() {",
   "the sketch has a character outside of comments and literals that this test does not read (line 41), and up to the"
   "re this test found no definition of saveModel()"},
  {"a line that begins with `##` and opens a brace, in a part that the preprocessor leaves out", "static uint32_t modelKeyHash() {",
   "#if 0\n## as it was {\n#endif\nstatic uint32_t modelKeyHash() {",
   "the sketch has the `#if` block of line 22, which has no `#else` and does not close just the braces it opens (line"
   " 24), and up to there this test found no definition of modelKeyHash()"},
  {"a `'` and a point right after a number, in a part that the preprocessor leaves out", "static void saveModel() {",
   "#if 0\n  1'.5;\n#endif\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 40), and up to there this test found no definition of saveModel()"},
  {"two `'` right after a number", "static void saveModel() {",
   "#if 0\n  1''a'b;\n#endif\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 40)"},
  {"a `'` before an exponent's sign in a number", "static void saveModel() {",
   "#if 0\n  1'e+'a';\n#endif\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 40)"},
  {"a `'` before an exponent's sign in a number, with a capital `E`", "static void saveModel() {",
   "#if 0\n  1'E-'a';\n#endif\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 40)"},
  {"a `'` before a hexadecimal exponent's sign in a number, with a small `p`", "static void saveModel() {",
   "#if 0\n  0x1'p+'a';\n#endif\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 40)"},
  {"a `'` before a hexadecimal exponent's sign in a number, after a `'` between digits", "static void saveModel() {",
   "static const double kOld = 0x1'0'P-2;\nstatic void saveModel() {",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 39)"},
  {"a number with a `'` before its exponent's sign, in the save function", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"o\"] = 1'e+5;",
   "saveModel() cannot be read by this test: it has a `'` in or after a number that compilers do not read alike (line"
   " 54)"},
  // No mistakes: the reading has to pass these
  {"other blanks and line breaks in the hash", "h.flag(rec.volts > 0.0f);", "h . flag ( rec.volts\n        >0.0f ) ;", nullptr},
  {"a write over two lines, with a comment between", "obj[\"l\"] = rec.level;", "obj[\"l\"] =  // the level\n        rec . level;",
   nullptr},
  {"constants written beside the fields", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"ver\"] = 2;\n    obj[\"kind\"] = \"model\";\n    obj[\"sep\"] = ',';\n"
   "    obj[\"old\"] = false;",
   nullptr},
  {"several fields' own questions, with `||` between them", "obj[\"l\"] = rec.level;",
   "if (rec.level > 0.0f || rec.volts > 0.0f || rec.voltsEpoch > 0.0 || rec.bars >= 0 || rec.label[0] != '\\0' ||\n"
   "        rec.alarmActive || rec.longitude != 0.0f) {\n      obj[\"l\"] = rec.level;\n    }",
   nullptr},
  {"a write under its own set test or another field's", "obj[\"a\"] = rec.alarmActive;",
   "if (rec.alarmActive || rec.level > 0.0f) obj[\"a\"] = rec.alarmActive;", nullptr},
  {"a block's condition that asks for a second field as well, around a field that is asked for itself",
   "if (rec.volts > 0.0f) {\n      obj[\"v\"] = rec.volts;\n      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.volts > 0.0f || rec.level > 0.0f) {\n      obj[\"v\"] = rec.volts;\n    }\n    if (rec.volts > 0.0f) {\n"
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   nullptr},
  {"a block's condition that asks for a second field as well, and inside it one that asks for just what the field is saved with",
   "if (rec.volts > 0.0f) {\n      obj[\"v\"] = rec.volts;\n      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.volts > 0.0f || rec.level > 0.0f) {\n      obj[\"v\"] = rec.volts;\n"
   "      if (rec.volts > 0.0f) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   nullptr},
  {"inside the block that asks for just what a field is saved with, a condition that asks for more",
   "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "      if (rec.volts > 0.0f || rec.bars >= 0) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;", nullptr},
  {"a field that is saved with another, under its own question alone", "      obj[\"ve\"] = (uint32_t)rec.voltsEpoch;\n    }",
   "    }\n    if (rec.voltsEpoch > 0.0) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;", nullptr},
  {"a place's time under both of the place's questions, in a block of its own and in the other order",
   "      obj[\"pe\"] = (uint32_t)rec.placeEpoch;\n    }",
   "    }\n    if (rec.longitude != 0.0f || rec.latitude != 0.0f) obj[\"pe\"] = (uint32_t)rec.placeEpoch;", nullptr},
  {"a reading that is saved with a flag, in the flag's block", "obj[\"rp\"] = true;",
   "obj[\"rp\"] = true;\n      obj[\"re\"] = (uint32_t)rec.removalEpoch;", nullptr},
  {"a flag's block with a write of its own and one under a further condition", "obj[\"rp\"] = true;",
   "obj[\"rp\"] = true;\n      if (rec.removalEpoch > 0) obj[\"re\"] = (uint32_t)rec.removalEpoch;", nullptr},
  {"a flag's only write in a block of its own", "      obj[\"rp\"] = true;\n", "      {\n        obj[\"rp\"] = true;\n      }\n",
   nullptr},
  {"a block comment over two lines", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;  /* the level,\n       as it was reported */",
   nullptr},
  {"the hash's lines in another order", "h.text(rec.label);\n    h.flag(rec.alarmActive);",
   "h.flag(rec.alarmActive);\n    h.text(rec.label);", nullptr},
  {"an else that writes too", "obj[\"rp\"] = true;\n    }",
   "obj[\"rp\"] = true;\n    } else {\n      obj[\"kept\"] = true;\n    }", nullptr},
  {"flags declared in one line", "bool removalPending;", "bool spare, removalPending, last = true;", nullptr},
  {"a flag with a first value", "bool alarmActive;", "bool alarmActive = false;", nullptr},
  {"a flag whose first value is a constant's name or a number", "bool alarmActive;",
   "bool alarmActive = kAlarmAtStart, spare = 0;", nullptr},
  {"arrays of flags beside a flag, in one line", "bool removalPending;",
   "bool spare[2], removalPending, last[kCount + 1][kTable[0, 1]];", nullptr},
  {"numbers declared in one line, the hashed one last", "float latitude;", "float spare = 0, north[2], latitude;", nullptr},
  {"a number of another type that holds its value", "float latitude;", "int32_t latitude;", nullptr},
  {"a member of a class that no hash reads", "char runtimeOnly[8];", "String runtimeOnly;\n  ns::Thing *other, more;", nullptr},
  {"members whose names begin with the words that declare a type", "bool muted;",
   "bool muted, usingBackup, typedefed, structural, classB, unionized, enumerated, typenames;", nullptr},
  {"the words that declare a type in a comment of the record's struct", "bool alarmActive;",
   "bool alarmActive;  // no typedef, using, struct, class, union, enum or typename is declared here", nullptr},
  {"the words that declare a type in a comment, in a text and in names of the save function", "JsonDocument doc;",
   "JsonDocument doc;  // no typedef, using, struct, class, union, enum or typename is declared here\n"
   "  const char *words = \"using struct class union enum typedef typename\";\n"
   "  bool usingFlash = true, classic = false, enumerate = false;",
   nullptr},
  {"`/*` behind `//` on a preprocessor line: no comment begins there", "  writeModel(doc);\n#endif\n}",
   "  writeModel(doc);\n#endif  // of the block that begins with /* only with a file system\n}", nullptr},
  {"`/*` in a text on a preprocessor line: no comment begins there", "#ifdef FILESYSTEM_AVAILABLE\n  if (gModelCount == 0) {",
   "#ifdef FILESYSTEM_AVAILABLE\n#pragma message(\"/* no comment\")\n  if (gModelCount == 0) {", nullptr},
  {"an empty block comment", "obj[\"l\"] = rec.level;", "obj[\"l\"] = /**/ rec.level;", nullptr},
  {"an empty block comment on a preprocessor line", "#endif", "#endif /**/", nullptr},
  {"a name that a raw string could begin with, and no string after it", "JsonDocument doc;", "JsonDocument doc;\n  int R = 0;",
   nullptr},
  {"a form feed and a vertical tab between tokens", "obj[\"l\"] = rec.level;", "obj[\"l\"] =\f\vrec.level;", nullptr},
  {"blanks after the function's opening brace", "static void saveModel() {", "static void saveModel() { \t", nullptr},
  {"a condition inside a condition", "obj[\"ve\"] = (uint32_t)rec.voltsEpoch;",
   "if (rec.voltsEpoch > 0.0) obj[\"ve\"] = (uint32_t)rec.voltsEpoch;", nullptr},
  {"a reading that the test names and the model did not save", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    if (rec.readingEpoch > 0.0) obj[\"re\"] = (uint32_t)rec.readingEpoch;", nullptr},
  {"a field only a comment names", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;  // rec.owner is not saved", nullptr},
  {"two question marks that are no trigraph", "obj[\"l\"] = rec.level;", "obj[\"l\"] = rec.level;  // a reading?? yes", nullptr},
  {"a string that holds quotes and what looks like a write", "obj[\"l\"] = rec.level;",
   "obj[\"l\"] = rec.level;\n    obj[\"q\"] = \"\\\"; obj[\\\"o\\\"] = rec.owner; //\";", nullptr},
  {"the save function returns a value", "static void saveModel() {", "static bool saveModel() {", nullptr},
  {"other code before the loop", "if (gModelCount == 0) {", "if (!gReady || gModelCount == 0) {", nullptr},

  // What is code and what is not, before a definition and on its first line
  {"a copy of the save function in a block comment, beside the one in use", "static void saveModel() {",
   "/* as it was:\nstatic void saveModel() {\n}\n*/\nstatic void saveModel() {", nullptr},
  {"a copy of the save function in a raw string, beside the one in use", "static void saveModel() {",
   "static const char kAsItWas[] = R\"OLD(\nstatic void saveModel() {\n}\n)OLD\";\nstatic void saveModel() {", nullptr},
  {"a copy of the record's struct in a block comment, beside the one in use", "struct ModelRecord {",
   "/* as it was:\nstruct ModelRecord {\n  float alarmActive;\n};\n*/\nstruct ModelRecord {", nullptr},
  {"a comment after the save function's first line", "static void saveModel() {", "static void saveModel() {  // saves the model",
   nullptr},
  {"a comment in the hash's first line, before its type", "static uint32_t modelKeyHash() {",
   "static /* in this file alone */ uint32_t modelKeyHash() {", nullptr},
  {"a comment after the struct's first line", "struct ModelRecord {", "struct ModelRecord {  /* one record */", nullptr},
  {"a type with `::`, `<`, `,` and `*` in the save function's first line", "static void saveModel() {",
   "static std::pair<bool, const char *> saveModel() {", nullptr},
  {"a type with `&` in the hash's first line", "static uint32_t modelKeyHash() {",
   "static const uint32_t & modelKeyHash() {", nullptr},
  {"a string that holds what begins a comment", "static uint32_t modelKeyHash() {",
   "static const char kNote[] = \"/* no comment\";\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a character literal that holds a quote, and one that holds an apostrophe", "static uint32_t modelKeyHash() {",
   "static const char kQuote = '\"', kTick = '\\'';\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a string with a quote after a backslash, and a backslash before its end", "static uint32_t modelKeyHash() {",
   "static const char kPath[] = \"C:\\\\\\\"model\\\\\";\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a raw string that holds a quote, braces, a comment's end, a preprocessor line and a parenthesis",
   "static uint32_t modelKeyHash() {",
   "static const char kPage[] = R\"HTML(<a href=\"x\">{ */ ) \"\n#if 0\n}}</a>)HTML\";\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a raw string with 16 characters between its quote and its parenthesis", "static uint32_t modelKeyHash() {",
   "static const char kPage[] = u8R\"abcdefghijklmnop(\n{)abcdefghijklmnop\";\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a name that ends with R before a string that holds a parenthesis", "static uint32_t modelKeyHash() {",
   "static const char kNote[] = MODEL_STR\"/* (\";\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a number with letters right before a string, in a part that the preprocessor leaves out", "static uint32_t modelKeyHash() {",
   "#if 0\n  0R\"/*(\" 1.5e+R\"{(\";\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"an apostrophe in a part that the preprocessor leaves out, before what would begin a comment", "static uint32_t modelKeyHash() {",
   "#if 0\n  the model's hash /* no comment\n#endif\nstatic bool gSpare;\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a quote in a part that the preprocessor leaves out, before what would begin a raw string", "static uint32_t modelKeyHash() {",
   "#if 0\n  say \"the hash R\"OLD(\n#endif\nstatic bool gSpare;\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a macro of several lines with braces, a quote and a `#` in them", "static uint32_t modelKeyHash() {",
   "#define MODEL_EACH(i) \\\n  for (uint8_t i = 0; i < gModelCount; ++i) { \\\r\n    Serial.println(#i \"}\"); \\\n  }\n"
   "static uint32_t modelKeyHash() {",
   nullptr},
  {"a `#if` line that goes on in the next one", "static uint32_t modelKeyHash() {",
   "#if defined(MODEL_WIDE) || \\\n    defined(MODEL_NARROW)\nstatic bool gSized = true;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a `#` behind code, in a part that the preprocessor leaves out", "static uint32_t modelKeyHash() {",
   "#if 0\n  see issue #12; /* and\n  more */ static bool gOld; #endif ;\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a `#if` block in a function before the hash whose two parts each open a brace", "static uint32_t modelKeyHash() {",
   "static int modelLimit() {\n#ifdef MODEL_WIDE\n  if (gWide) {\n#else\n  if (gNarrow) {\n#endif\n    return 16;\n  }\n"
   "  return 8;\n}\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a namespace before the hash that each part of a `#if` block closes", "static uint32_t modelKeyHash() {",
   "namespace early {\nstatic bool gEarly;\n#ifdef MODEL_WIDE\n}\n#else\n}\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a template in a part of a `#if` block, and a declaration outside of the block before the hash",
   "static uint32_t modelKeyHash() {",
   "#ifdef MODEL_AS_TEMPLATE\ntemplate <typename T>\n#endif\nstatic bool gPlain = true;\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a number with an apostrophe between its digits, and a comment after it", "static uint32_t modelKeyHash() {",
   "static const long kPerDay = 86'400; /* seconds */\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a `#if` block of three whole parts before the hash", "static uint32_t modelKeyHash() {",
   "#ifdef MODEL_DEBUG\nstatic void debugModel() {\n}\n#elif defined(MODEL_QUIET)\nstatic bool gQuiet = true;\n#else\n"
   "static bool gQuiet = false;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a `#if` block inside a function before the hash, with braces that each part closes", "static uint32_t modelKeyHash() {",
   "static int modelLimit() {\n#if defined(MODEL_WIDE)\n  if (gWide) {\n    return 16;\n  }\n#elifdef MODEL_NARROW\n "
   " { return 4; }\n"
   "#elifndef MODEL_PLAIN\n  { return 6; }\n#endif\n  return 8;\n}\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"braces in preprocessor lines", "static uint32_t modelKeyHash() {",
   "#define MODEL_BEGIN {\n#define MODEL_END }\n#define MODEL_ENDS } }\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a preprocessor line after a comment on its line", "static uint32_t modelKeyHash() {",
   "/* the debug build */ #ifdef MODEL_DEBUG\nstatic bool gDebug = true;\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a preprocessor line after a comment over two lines that begins its line", "static uint32_t modelKeyHash() {",
   "/* the debug\n   build */ #ifdef MODEL_DEBUG\nstatic bool gDebug = true;\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"`#` and `##` in a preprocessor line, and blanks before a preprocessor line's name", "static uint32_t modelKeyHash() {",
   "#define MODEL_NAME(x) #x \"_\" x##_model\n#  ifdef MODEL_DEBUG\nstatic bool gDebug = true;\n #\tendif\nstatic uint32_t "
   "modelKeyHash() {",
   nullptr},
  {"a comment and a raw string in a preprocessor line that end in it", "static uint32_t modelKeyHash() {",
   "#define MODEL_PAGE /* the page */ R\"HTML(<p>)HTML\"\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a backslash at a line's end in a block comment and in a raw string", "static uint32_t modelKeyHash() {",
   "/* a path: C:\\models\\\n   and a star * \\\n */\nstatic const char kArt[] = R\"ART(\\\n)ART\";\nstatic uint32_t "
   "modelKeyHash() {",
   nullptr},
  {"question marks that change nothing, and what would be a digraph in a string", "static uint32_t modelKeyHash() {",
   "static const char kAsk[] = \"what?\?! (?\?) <%= level %>\";  // really?\?) or ?\?' and ?\?=\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"the hash right after a `#if` block that holds only preprocessor lines", "static uint32_t modelKeyHash() {",
   "#ifndef MODEL_MAX\n#define MODEL_MAX 8\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a line comment that ends with a backslash and a letter", "static uint32_t modelKeyHash() {",
   "// a path: C:\\models\\x\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a carriage return alone after the last definition's end, as the sketch's last character",
   "writeModel(doc);\n#endif\n}\n", "writeModel(doc);\n#endif\n}\n\r", nullptr},
  {"something that this test does not read, after the last definition's end", "writeModel(doc);\n#endif\n}\n",
   "writeModel(doc);\n#endif\n}\n#define MODEL_LATER \\\n  1\n/* and a comment that does not end\n", nullptr},
  {"`#include` lines in their plain forms, with comments", "static uint32_t modelKeyHash() {",
   "#include <model/old.h>  // as it was\n#include \"model-old+1.h\" /* too */ // and so on\n#  include<Model_2.h>\n#"
   " include_next <model.h>\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"`__has_include` in its plain forms, and where it names no file", "static uint32_t modelKeyHash() {",
   "#if defined(__has_include) && __has_include(<model.h>)\n#include <model.h>\n#elif __has_include( \"model/old.h\" "
   ") || __has_include_next(<model.h>)\n#endif\n#ifdef __has_include\n#define MODEL_HAS(x) __has_include(x) && !__has"
   "_include()\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a name right behind a string's second quote that begins no raw string", "static uint32_t modelKeyHash() {",
   "#if 0\n  \"the hash\"LR \"x\"xR\"(y)\" 'a'R 'b';\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a raw string after a blank behind another string's second quote", "static uint32_t modelKeyHash() {",
   "static const char kTwo[] = \"one\" R\"(two { )\" \"three\"\n    R\"OLD(#if 0)OLD\";\nstatic uint32_t modelKeyHash"
   "() {",
   nullptr},
  {"the word `include` where it names no file", "static uint32_t modelKeyHash() {",
   "#define MODEL_INCLUDE include <model's.h>\nstatic bool include = false;\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a string that ends with two backslashes before its second quote, and one that ends its line with a quote after a "
   "backslash", "static uint32_t modelKeyHash() {",
   "static const char kSlash[] = \"a\\\\\";\n#if 0\n  it said \"no\\\"\n  ;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"lines that begin with `##`, in a part that the preprocessor leaves out", "static uint32_t modelKeyHash() {",
   "#if 0\n## as it was;\n### and before that;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a hexadecimal number that ends with `E` before a closing brace, character literals after a sign, and a `'` after "
   "a number that every compiler reads alike", "static uint32_t modelKeyHash() {",
   "static const int kOdd[] = {1+'a', 2-'b', 0x1E};\nstatic const long kMask = 0xFFFF'E000;\n#if 0\n  1.'5' {\n  the "
   "2' {\n  ;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a question mark, one character and a slash; a brace right after a comment's end; `*` and a backslash inside a lin"
   "e of a comment; a sign and `%`; a line that begins with a brace and goes on with a comment of two lines",
   "static uint32_t modelKeyHash() {",
   "static const int kHalf = gModelCount ?2/2 : (7)%2;\nnamespace old {/* nothing, and the pattern *\\d+ */}\nnamespa"
   "ce older {\n} /* its end,\n   told in two lines */\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a hexadecimal number that ends with `E` right before a comment, and a character literal after a member's name that "
   "ends with `e` and a sign", "static uint32_t modelKeyHash() {",
   "static const int kMore[] = {0x1E/* thirty, not `{` */, gFirst.code+'0'};\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"`__has_include` of something that is no file's name and begins no comment, in a part that the preprocessor leaves "
   "out", "static uint32_t modelKeyHash() {",
   "#if 0\n#if __has_include(M/2) || __has_include(M*2) || __has_include(/2)\n#endif\n#endif\nstatic uint32_t modelKeyH"
   "ash() {",
   nullptr},
  {"a macro whose second line begins with `#`", "static uint32_t modelKeyHash() {",
   "#define MODEL_TEXT(x) \\\n  #x\nstatic uint32_t modelKeyHash() {", nullptr},
  {"`##` first on its line after a comment that began behind code, in a part that the preprocessor leaves out",
   "static uint32_t modelKeyHash() {",
   "#if 0\n  as it was; /* and\n  before */ ## more;\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"the sketch without a line feed at its end", "#endif\n}\n", "#endif\n}", nullptr},
  {"the sketch ends with a line comment, and no line feed after it", "#endif\n}\n", "#endif\n}\n// the end", nullptr},
  {"the sketch ends with a preprocessor line, and no line feed after it", "#endif\n}\n",
   "#endif\n}\n#ifdef MODEL_MORE\n#endif", nullptr},
  {"the sketch ends with a preprocessor line that has one apostrophe in it, and no line feed after it", "#endif\n}\n",
   "#endif\n}\n#define MODEL_NOTE it's the end", nullptr},
  {"the sketch ends with a macro of two lines whose second is the save function's first line, and no line feed after it",
   "#endif\n}\n", "#endif\n}\n#define MODEL_OLD \\\nstatic void saveModel() {", nullptr},
  {"a raw string that holds nothing, and a macro whose second line begins with a brace", "static uint32_t modelKeyHash() {",
   "static const char kNone[] = R\"()\";\n#define MODEL_BLOCK \\\n{ }\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a `#if` block before any code, and the struct right after it", "\nstruct ModelRecord {",
   "\n#ifndef MODEL_H\n#define MODEL_H\n#endif\nstruct ModelRecord {",
   nullptr},
  {"a raw string as the sketch's very first characters", "\nstruct ModelRecord {",
   "R\"(as it was)\";\nstruct ModelRecord {",
   nullptr},
  {"numbers with a `'` between their digits, before the hash", "static uint32_t modelKeyHash() {",
   "static const long kBaud = 115'200;\nstatic const double kBig = 0x7fff'ffffL + 1'0e+1 + 1e+5;\n#if 0\n  it's 5 o'c"
   "lock;\n#endif\nstatic uint32_t modelKeyHash() {",
   nullptr},
  {"a macro whose second line is empty, right before the hash", "static uint32_t modelKeyHash() {",
   "#define MODEL_NONE \\\n\nstatic uint32_t modelKeyHash() {", nullptr},
  {"`##` right before a string that holds a brace, in a part that the preprocessor leaves out", "static uint32_t modelKeyHash() {",
   "#if 0\n  model ##\"}\";\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a preprocessor line whose second word is `include`, with `//` in what follows it, in a part that the preprocessor leaves out",
   "static uint32_t modelKeyHash() {", "#if 0\n#a include <model//old.h>\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
  {"a preprocessor line with a name of one letter that goes on in the next line, which holds a brace",
   "static uint32_t modelKeyHash() {", "#if 0\n#a \\\n  static bool gOld {\n#endif\nstatic uint32_t modelKeyHash() {", nullptr},
};

// A definition as it was, kept where the compiler does not take it, after the one in use,
// whose first line is written in a way that this test does not find. Read in the other's
// place, the copy would pass with fields that the sketch no longer has, or not yet. Each
// case puts the definition in use and `opens` before the first line of one of the model's
// three definitions, and `closes` after its end.
struct CopyCase {
  const char *what;
  int of;              // 0: saveModel(), 1: modelKeyHash(), 2: struct ModelRecord
  const char *opens;
  const char *closes;
  const char *words;   // what the reading has to say of it
};

static const char *const kCopyFirstLine[] = {"static void saveModel() {", "static uint32_t modelKeyHash() {",
                                             "struct ModelRecord {"};
static const char *const kCopyEnd[] = {"  writeModel(doc);\n#endif\n}\n", "  return h.value;\n}\n",
                                       "  double readingEpoch;\n};\n"};
static const char *const kCopyInUse[] = {
  "static void\nsaveModel() {\n  saveModelAnotherWay();\n}\n",
  "static uint32_t modelKeyHash()\n{\n  return hashModelAnotherWay();\n}\n",
  "struct ModelRecord\n{\n  float alarmActive;  // and the other members\n};\n",
};

static const CopyCase kCopyCases[] = {
  // Where the copy is no code at all
  {"the save function as it was, in a block comment", 0, "/* as it was:\n", "*/\n", "0 definitions of saveModel() in its code"},
  {"the hash as it was, in a block comment", 1, "/* as it was:\n", "*/\n", "0 definitions of modelKeyHash() in its code"},
  {"the record's struct as it was, in a block comment", 2, "/* as it was:\n", "*/\n",
   "0 lines `struct ModelRecord {` in its code"},
  {"the save function as it was, in a block comment that begins with `/*/`", 0, "/*/ as it was:\n", "*/\n",
   "0 definitions of saveModel() in its code"},
  {"the save function as it was, in a raw string", 0, "static const char kAsItWas[] = R\"OLD(\n", ")OLD\";\n",
   "0 definitions of saveModel() in its code"},
  {"the record's struct as it was, in a raw string with a prefix", 2, "static const char16_t kAsItWas[] = uR\"OLD(\n",
   ")OLD\";\n", "0 lines `struct ModelRecord {` in its code"},
  {"the save function as it was, in a raw string of a wide type", 0, "static const wchar_t kAsItWas[] = LR\"(\n", ")\";\n",
   "0 definitions of saveModel() in its code"},
  {"the save function as it was, in a raw string of a 32-bit type", 0, "static const char32_t kAsItWas[] = UR\"_(\n", ")_\";\n",
   "0 definitions of saveModel() in its code"},
  {"the save function as it was, in a raw string with 16 characters between its quote and its parenthesis", 0,
   "static const char kAsItWas[] = R\"abcdefghijklmnop(\n", ")abcdefghijklmnop\";\n", "0 definitions of saveModel() in its code"},
  {"the save function as it was, in a comment that begins after a number with an apostrophe between its digits, in a "
   "part that the preprocessor leaves out",
   0, "#if 0\n  2's /* as it was:\n#endif\n", "*/\n#endif\n", "0 definitions of saveModel() in its code"},
  // Where it is code that the compiler leaves out, or takes for something else
  {"the save function as it was, inside `#if 0`", 0, "#if 0\n", "#endif\n",
   "saveModel() is defined in line 44 inside the `#if` block that begins in line 43"},
  {"the hash as it was, inside `#ifdef`", 1, "#ifdef MODEL_OLD\n", "#endif\n",
   "modelKeyHash() is defined in line 27 inside the `#if` block that begins in line 26"},
  {"the record's struct as it was, inside `#ifndef`", 2, "#ifndef MODEL_NEW\n", "#endif\n",
   "`struct ModelRecord` is defined in line 7 inside the `#if` block that begins in line 6"},
  {"the save function as it was, in the last part of a `#if` block", 0,
   "#ifdef MODEL_NEW\nstatic bool gNew = true;\n#else\n", "#endif\n",
   "saveModel() is defined in line 46 inside the `#if` block that begins in line 43"},
  {"the save function as it was, inside `#if 0` after a comment on that line", 0, "/* off */ #  if 0\n", "#endif\n",
   "saveModel() is defined in line 44 inside the `#if` block that begins in line 43"},
  {"the save function as it was, as a function of a struct", 0, "struct OldModel {\n", "};\n",
   "saveModel() is defined in line 44 inside the braces that open in line 43"},
  {"the record's struct as it was, inside a namespace", 2, "namespace old {\n", "}\n",
   "`struct ModelRecord` is defined in line 7 inside the braces that open in line 6"},
  {"the hash as it was, inside a namespace in a namespace", 1, "namespace old { namespace older {\n", "} }\n",
   "modelKeyHash() is defined in line 27 inside the braces that open in line 26"},
  {"the save function as it was, as a template", 0, "template <typename T>\n", "",
   "saveModel() is defined in line 44 after the code in line 43, which does not end a declaration (with `;` or `}`)"},
  {"the record's struct as it was, as a template", 2, "template <typename T>\n", "",
   "`struct ModelRecord` is defined in line 7 after the code in line 6, which does not end a declaration (with `;` or "
   "`}`)"},
  {"the save function as it was, as a template with a `#if` block that holds only preprocessor lines before it", 0,
   "template <typename T>\n#ifndef MODEL_MAX\n#define MODEL_MAX 8\n#endif\n", "",
   "saveModel() is defined in line 47 after the code in line 43, which does not end a declaration (with `;` or `}`)"},
  {"the save function as it was, as a template in one part of a `#if` block", 0,
   "#ifdef MODEL_AS_TEMPLATE\ntemplate <typename T>\n#else\nstatic bool gPlain = true;\n#endif\n", "",
   "saveModel() is defined in line 48 after the preprocessor's choice in line 45, which stands in the middle of a "
   "declaration (after code that does not end with `;` or `}`)"},
  // Where the test cannot tell, because a compiler can read what stands before it another way
  {"the save function as it was, inside `#if 0` that is spelled with a trigraph", 0, "?\?=if 0\n", "?\?=endif\n",
   "the sketch has a trigraph (`?\?` and a third character, which a compiler may read as one other character) (line 43), "
   "and up to there this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace whose braces are trigraphs", 0, "namespace old ?\?<\n", "?\?>\n",
   "the sketch has a trigraph"},
  {"the save function as it was, behind a quote that a trigraph takes away", 0,
   "static const int kOld = 1 ?\?'1'; /* as it was:\n", "*/ static const char kMore = '1';\n", "the sketch has a trigraph"},
  {"the save function as it was, inside `#if 0` that is spelled with a digraph", 0, "%:if 0\n", "%:endif\n",
   "the sketch has a digraph (`<%`, `%>` or `%:`, which a compiler reads as a brace or as `#`) (line 43), and up to there "
   "this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace whose brace is a digraph", 0, "namespace old <%\n", "}\n",
   "the sketch has a digraph"},
  {"the save function as it was, inside a namespace that a digraph closes after it", 0,
   "static const int kOld = 1 %> 0;\nnamespace old {\n", "}\n", "the sketch has a digraph"},
  {"the save function as it was, in a raw string that a comment's end hides, which a backslash splits over two lines", 0,
   "/* as it was *\\\n/ static const char kAsItWas[] = R\"OLD( */\n", ")OLD\";\n",
   "the sketch has a comment with `*` and a backslash at the end of a line (line 43), and up to there this test found no "
   "definition of saveModel()"},
  {"the save function as it was, in a comment that begins after a carriage return in a line comment", 0,
   "// as it was: \r/*\n", "*/\n",
   "the sketch has a carriage return without a line feed after it (line 43), and up to there this test found no "
   "definition of saveModel()"},
  {"the save function as it was, inside `#if 0` behind an `#endif` that begins no preprocessor line", 0,
   "#if 0\nstatic int gOld; /*\n*/ #endif\n", "#endif\n",
   "the sketch has a `#` that begins its line and no preprocessor line, after a comment that began behind code (line 45), "
   "and up to there this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace that a brace in a preprocessor line seems to close, after a comment", 0,
   "namespace old {\n#define MODEL_OLD /*\n*/ }\n", "}\n",
   "the sketch has a preprocessor line that goes on in the next one, with a comment or a raw string (line 44), and up to "
   "there this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace that a brace in a preprocessor line seems to close, after a raw string",
   0, "namespace old {\n#define MODEL_OLD R\"OLD(\n)OLD\" }\n", "}\n",
   "the sketch has a preprocessor line that goes on in the next one, with a comment or a raw string (line 44)"},
  {"the save function as it was, inside a namespace that a part of `#if 0` seems to close", 0,
   "namespace old {\n#if 0\n}\n#endif\n", "}\n",
   "the sketch has the `#if` block of line 44, which has no `#else` and does not close just the braces it opens (line "
   "46), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace that one part of a `#if` block opens and the next one closes (#else)", 0,
   "#ifdef MODEL_OLD\nnamespace old {\n#else\n}\n#endif\n", "#ifdef MODEL_OLD\n}\n#endif\n",
   "the sketch has a closing brace with no brace open (line 46), and up to there this test found no definition of "
   "saveModel()"},
  {"the same with #elif", 0, "#ifdef MODEL_OLD\nnamespace old {\n#elif defined(MODEL_OLDER)\n}\n#endif\n",
   "#ifdef MODEL_OLD\n}\n#endif\n",
   "the sketch has a closing brace with no brace open (line 46), and up to there this test found no definition of "
   "saveModel()"},
  {"the same with #elifdef", 0, "#ifdef MODEL_OLD\nnamespace old {\n#elifdef MODEL_OLDER\n}\n#endif\n",
   "#ifdef MODEL_OLD\n}\n#endif\n",
   "the sketch has a closing brace with no brace open (line 46), and up to there this test found no definition of "
   "saveModel()"},
  {"the same with #elifndef", 0, "#ifdef MODEL_OLD\nnamespace old {\n#elifndef MODEL_OLDER\n}\n#endif\n",
   "#ifdef MODEL_OLD\n}\n#endif\n",
   "the sketch has a closing brace with no brace open (line 46), and up to there this test found no definition of "
   "saveModel()"},
  {"the save function as it was, inside a namespace that only one part of a `#if` block opens", 0,
   "#ifdef MODEL_OLD\nnamespace old {\n#else\n#endif\n", "#ifdef MODEL_OLD\n}\n#endif\n",
   "the sketch has a part of the `#if` block of line 43 that leaves more or fewer braces open than the part before it "
   "(line 46), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, inside a namespace that only the last of three parts does not open", 0,
   "#ifdef MODEL_OLD\nnamespace old {\n#elif defined(MODEL_OLDER)\nnamespace older {\n#else\n#endif\n",
   "#ifndef MODEL_NEW\n}\n#endif\n",
   "the sketch has a part of the `#if` block of line 43 that leaves more or fewer braces open than the part before it "
   "(line 48)"},
  {"the save function as it was, inside a namespace that each part of a `#if` block opens", 0,
   "#ifdef MODEL_OLD\nnamespace old {\n#else\nnamespace older {\n#endif\n", "}\n",
   "saveModel() is defined in line 48 inside the braces that open in line 46"},
  {"the save function as it was, in a comment that does not end", 0, "/* as it was:\n", "",
   "the sketch has a comment that does not end (line 43), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, in a raw string that does not end", 0, "static const char kAsItWas[] = R\"OLD(\n", ")OLDER\";\n",
   "the sketch has a raw string that does not end (line 43), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, in a raw string with a blank between its quote and its parenthesis", 0,
   "static const char kAsItWas[] = R\"as it was(\n", ")as it was\";\n",
   "the sketch has a raw string that has more between its quote and its parenthesis than letters, digits and `_`, 16 at "
   "most (line 43), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, in a raw string with 17 characters between its quote and its parenthesis", 0,
   "static const char kAsItWas[] = R\"abcdefghijklmnopq(\n", ")abcdefghijklmnopq\";\n",
   "the sketch has a raw string that has more between its quote and its parenthesis than letters, digits and `_`, 16 at "
   "most (line 43)"},
  {"the save function as it was, behind a raw string that stands right after another string's second quote and holds "
   "a `#if 0`: a compiler that takes the `R` for the first string's end reads that line",
   0, "#if 0\n  \"as it was:\"R\"OLD(\n#if 0\n)OLD\"\n#endif\n", "#endif\n",
   "the sketch has a raw string right after the closing quote of another literal"},
  {"the save function as it was, in a comment that begins behind a file's name with `//` in it",
   0, "#include <model//old.h> /* as it was:\n", "*/\n",
   "the sketch has the name of a file to include that is not"},
  {"the hash as it was, in a comment that begins behind a file's name with a backslash before its second quote",
   1, "#include \"model\\\" /* as it was: \"\n", "*/\n",
   "the sketch has the name of a file to include that is not"},
  {"the save function as it was, in a comment that begins behind `__has_include()` of a file's name with `//` in it a"
   "nd holds the `#endif`",
   0, "#if __has_include(<model//old.h>) /* as it was:\n#endif\n", "*/\n#endif\n",
   "the sketch has the name of a file to include that is not"},
  {"the record's struct as it was, in a comment that begins behind a `#include` line's second file's name",
   2, "#include <model.h> <old//.h> /* as it was:\n", "*/\n",
   "the sketch has a `#include` line with more in it than the file's name and a comment"},
  {"the save function as it was, after a string whose line ends with two backslashes and takes the `#endif` with it",
   0, "#if 0\n  \"as it was: \\\\\n#endif\n", "#endif\n",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 44), and up to there this t"
   "est found no definition of saveModel()"},
  {"the save function as it was, in a block comment with the trigraph for a backslash after it",
   0, "/* as it was;\n", "?\?/ */\n",
   "the sketch has a trigraph (`?\?` and a third character, which a compiler may read as one other character) (line 7"
   "8), and up to there this test found no definition of saveModel()"},
  {"the hash as it was, in a block comment that `*` and a backslash at a line's end close for the compiler",
   1, "/* as it was;\n", "*\\\n/ static bool gOld; /* */\n",
   "the sketch has a comment with `*` and a backslash at the end of a line (line 43), and up to there this test found"
   " no definition of modelKeyHash()"},
  {"the record's struct as it was, in a block comment with the trigraph for a backslash after it",
   2, "/* as it was;\n", "?\?/ */\n",
   "the sketch has a trigraph"},
  {"the save function as it was, in a comment that begins behind a number with a `'` and a point after it, in a part "
   "that the preprocessor leaves out: an older GCC (g++ 9) takes both for the number's, and reads the comment",
   0, "#if 0\n  1'.5 /* as it was:\n#endif\n", "*/\n#endif\n",
   "the sketch has a `'` in or after a number that compilers do not read alike (before a `.`, before a second `'` or "
   "before the sign of an exponent) (line 44), and up to there this test found no definition of saveModel()"},
  {"the save function as it was, in a comment that begins behind a string of a preprocessor line, which a backslash "
   "carries into the next line",
   0, "#define MODEL_OLD \"as it was \\\n\" /*\n", "*/\n",
   "the sketch has a line that goes on in the next one, with a backslash at its end (line 43), and up to there this t"
   "est found no definition of saveModel()"},
  {"the save function as it was, in a comment that begins a macro's second line",
   0, "#define MODEL_OLD \\\n/* as it was:\n", "*/\n",
   "the sketch has a preprocessor line that goes on in the next one, with a comment or a raw string (line 44), and up to "
   "there this test found no definition of saveModel()"},
  {"the hash as it was, in a raw string that begins a macro's second line",
   1, "#define MODEL_OLD \\\nR\"OLD(\n", ")OLD\"\n",
   "the sketch has a preprocessor line that goes on in the next one, with a comment or a raw string (line 27), and up to "
   "there this test found no definition of modelKeyHash()"},
  {"the save function as it was, in a comment that begins right behind `##`, in a part that the preprocessor leaves out",
   0, "#if 0\n  model ##/* as it was:\n#endif\n", "*/\n#endif\n", "0 definitions of saveModel() in its code"},
};

// `text` with `from`, which has to be in it once, replaced by `to`
static std::string changed(const std::string &text, const char *from, const char *to, bool &once) {
  const std::string old = from;
  const size_t at = text.find(old);
  once = at != std::string::npos && text.find(old, at + 1) == std::string::npos;
  if (!once) return text;
  return text.substr(0, at) + to + text.substr(at + old.size());
}

// What the reading is told of the model
static SavedFile modelFile() {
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
  knownFields(model, kModelReadings, kModelSavedWith, kModelSetTests, kModelInSeconds);
  model.knownOrNot = setOf(kModelKnownOrNot);
  return model;
}

// The model with a copy of one of its definitions kept as a case says
static std::string withCopy(const CopyCase &c, bool &once) {
  bool first = false, end = false;
  const std::string firstLine = kCopyFirstLine[c.of];
  const std::string withIt = std::string(kCopyInUse[c.of]) + c.opens + firstLine;
  std::string sketch = changed(kModelSketch, firstLine.c_str(), withIt.c_str(), first);
  sketch = changed(sketch, kCopyEnd[c.of], (std::string(kCopyEnd[c.of]) + c.closes).c_str(), end);
  once = first && end;
  return sketch;
}

static void ownCases() {
  const SavedFile model = modelFile();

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

  for (const CopyCase &c : kCopyCases) {
    bool once = false;
    const std::string sketch = withCopy(c, once);
    Collected collected;
    gCollect = &collected;
    checkFile(sketch, model, nullptr);
    gCollect = nullptr;
    ++mistakes;
    check(once && collected.failures > 0 && collected.said.find(c.words) != std::string::npos,
          "the test's own case \"%s\" is a mistake, and the reading has to fail it with the words \"%s\". "
          "It said: %s",
          c.what, c.words, collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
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

  // The whole model with Windows line ends is no mistake either: a carriage return before a
  // line feed is a blank, also at the end of a comment or of a preprocessor line
  {
    std::string sketch;
    for (const char *c = kModelSketch; *c != '\0'; ++c) {
      if (*c == '\n') sketch += '\r';
      sketch += *c;
    }
    Collected collected;
    FieldSets sets;
    gCollect = &collected;
    const bool compared = checkFile(sketch, model, &sets);
    gCollect = nullptr;
    ++none;
    check(compared && collected.failures == 0 && sets.saved == setOf(kModelSaved) && sets.hashed == setOf(kModelHashed),
          "the test's own case \"the model with Windows line ends\" is no mistake, and the reading has to pass "
          "it with the same fields. It took %s for saved and %s for hashed, and said: %s",
          listed(sets.saved).c_str(), listed(sets.hashed).c_str(),
          collected.failures == 0 ? "nothing" : collected.said.c_str());
  }

  // A NUL character cannot stand in a case's text above, so these put one in, where the `@`
  // is. With a NUL after the backslash at a line's end a compiler still joins the next line
  // to it: the first comment goes on in that line, and the second one ends there, before a
  // write. In a literal a NUL is kept, and what reads a key up to its first NUL takes "l" and
  // "l", NUL for one key. Each is told with its line: the place that holds the NUL is looked at.
  struct WithNul {
    const char *what;
    const char *from;
    const char *to;
    const char *words;
  };
  static const WithNul kWithNul[] = {
    {"a NUL character after the backslash at a line's end, in a line comment", "obj[\"l\"] = rec.level;",
     "obj[\"l\"] = rec.level;  // the level \\@\n    obj[\"o\"] = rec.owner;",
     "saveModel() cannot be read by this test: it has a NUL character (line 53)"},
    {"a NUL character after the backslash at a line's end, in a block comment", "obj[\"l\"] = rec.level;",
     "obj[\"l\"] = rec.level;  /* the level *\\@\n/ obj[\"o\"] = rec.owner;  /* and whose it is */",
     "saveModel() cannot be read by this test: it has a NUL character (line 53)"},
    {"a NUL character inside a key, after the same key without one", "obj[\"l\"] = rec.level;",
     "obj[\"l\"] = rec.level;\n    obj[\"l@\"] = 0;",
     "saveModel() cannot be read by this test: it has a string or a character literal that does not end on its line, "
     "or holds a NUL character (line 54)"},
    {"a NUL character in a comment before the save function", "static void saveModel() {",
     "// as it was@\nstatic void saveModel() {",
     "the sketch has a NUL character (line 39), and up to there this test found no definition of saveModel()"},
    {"a NUL character in a raw string before the save function", "static void saveModel() {",
     "static const char kOld[] = R\"OLD(@)OLD\";\nstatic void saveModel() {",
     "the sketch has a NUL character (line 39), and up to there this test found no definition of saveModel()"},
    {"a NUL character in the code before the save function", "static void saveModel() {",
     "static int gOld = @0;\nstatic void saveModel() {",
     "the sketch has a NUL character (line 39), and up to there this test found no definition of saveModel()"},
  };
  for (const WithNul &c : kWithNul) {
    bool once = false;
    std::string sketch = changed(kModelSketch, c.from, c.to, once);
    const size_t at = sketch.find('@');
    if (at != std::string::npos) sketch[at] = '\0';
    Collected collected;
    gCollect = &collected;
    checkFile(sketch, model, nullptr);
    gCollect = nullptr;
    ++mistakes;
    check(once && at != std::string::npos && collected.failures > 0 && collected.said.find(c.words) != std::string::npos,
          "the test's own case \"%s\" is a mistake, and the reading has to fail it with the words \"%s\". It said: %s",
          c.what, c.words, collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
  }

  // What this test knows of the fields is held to itself as well: a field that is read as
  // known or not has a question, and no field is named twice for its question or for what it
  // is saved with, or with nothing that it is saved with
  {
    SavedFile noQuestion = model;
    noQuestion.setTests.erase("bars");
    Collected collected;
    gCollect = &collected;
    checkFile(kModelSketch, noQuestion, nullptr);
    gCollect = nullptr;
    ++mistakes;
    static const char kWords[] = "names rec.bars as read by modelKeyHash() only as known or not, and names no question";
    check(collected.failures > 0 && collected.said.find(kWords) != std::string::npos,
          "the test's own case \"known or not, and no question named\" is a mistake, and the reading has to fail "
          "it with the words \"%s\". It said: %s",
          kWords, collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
  }
  {
    static const SavedWith kTwoWith[] = {{"voltsEpoch", {"volts"}}, {"voltsEpoch", {"level"}}, {"removalEpoch", {}}};
    static const SetTest kTwoTests[] = {{"volts", ">0.0f", "0"}, {"level", ">0.0f", "0"}, {"volts", ">=0", "-1"}};
    SavedFile twice;
    twice.var = "rec";
    Collected collected;
    gCollect = &collected;
    knownFields(twice, kModelReadings, kTwoWith, kTwoTests, kModelInSeconds);
    gCollect = nullptr;
    ++mistakes;
    check(collected.failures == 3 &&
              collected.said.find("names twice what rec.voltsEpoch is saved with") != std::string::npos &&
              collected.said.find("names nothing that rec.removalEpoch is saved with") != std::string::npos &&
              collected.said.find("names two questions for whether rec.volts is set") != std::string::npos,
          "the test's own case \"a field named twice in a list, or with nothing that it is saved with\" is a mistake, "
          "and has to fail for each of the three. It said: %s",
          collected.failures == 0 ? "nothing, and passed it" : collected.said.c_str());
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
  knownFields(registry, kRegistryReadings, kRegistrySavedWith, kRegistrySetTests, kRegistryInSeconds);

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
  knownFields(metadata, kMetadataReadings, kMetadataSavedWith, kMetadataSetTests, kMetadataInSeconds);
  metadata.knownOrNot = setOf(kMetadataKnownOrNot);

  checkFile(sketch, registry, nullptr);
  checkFile(sketch, metadata, nullptr);

  printf("%-22s %s\n", "the saved fields", gFailures == 0 ? "ok" : "FAILED");
  printf("%ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
