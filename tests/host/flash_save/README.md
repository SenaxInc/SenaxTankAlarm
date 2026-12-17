# flash_save

Host tests for `TankAlarm-112025-Server-BluesOpta/TankAlarm_FlashSave.h`, which lets the server save the files it writes on its own schedule with fewer flash erases. One more test reads the server sketch itself and holds two of its lists of fields against each other.

```bash
make -C tests/host/flash_save test      # the checks, about a minute
make -C tests/host/flash_save report    # erases per save and per day, as tables
```

No ArduinoJson is needed. The suite builds with g++ or clang++ on Linux, macOS or WSL.

## Why saves wear the flash

The server's file system is LittleFS version 1 (`mbed::LittleFileSystem`). It keeps a folder in two flash blocks, and every change of the folder erases one of the two and writes it again. Nothing spreads that wear: the same two blocks take it for as long as they hold. All files directly in `/fs` share one such pair, and `/fs/history` has its own. What a file contains goes to fresh blocks at every save, so the size of a file does not matter. What matters is how often its folder changes.

A flash block is usually rated for about 100,000 erases. That figure is the one the project has used so far and is not taken from the data sheet of the Opta's chip.

## What is tested

`flash_save_test.cpp` runs the header against LittleFS version 1 itself (`littlefs1/`, the code behind `mbed::LittleFileSystem`, unchanged from Mbed OS 6.17.0) on a flash chip in RAM (`lfs1_chip.h`). The chip counts erases, and it can lose its power, report an error or go wrong unnoticed at any one of its operations.

- **Folder changes per save**, counted on the chip:

  | Save | Folder changes |
  |---|---|
  | by .tmp and rename (`tankalarm_posix_write_file_atomic`), also a file's first save | 5 |
  | in one step (`flashsave::rewriteInPlace`): open the file that is there, write it whole, close | 1 |
  | a one-step save whose open or write fails (on a full disk it is the write) | 0 |
  | a one-step save whose close reports an error | 0 or 1, counted as 1 |
  | a save by .tmp and rename that fails on a full disk | 2 |

- **Power cuts.** The power is cut at every operation of a one-step save, for files of many sizes, after thousands of saves in a row and in a folder long enough to need more than one pair of blocks. After each cut the file holds the old contents whole or the new ones whole, never a mix and never nothing, every other file is untouched, and the next save works.
- **Chip faults.** A program, an erase or a read reports an error, once or from then on, or a program goes wrong without a report. A save that reports success has the new contents in place. One whose open or write failed (`FAILED`) has left the old contents, and the folder's two blocks took no erase. One whose close reported an error (`UNSURE`) has the old contents or the new ones, whole: the close is where the new contents take the old ones' place, and the error can come before that, in it or after it. The folder's blocks took one erase or none, never more, and the server counts one.
- **A full disk.** A one-step save fails at the write and changes nothing. The file keeps what it had. That holds for a file of a few bytes too: LittleFS takes the block for the new contents at the write, not at the close.
- **The helper's own rules**, with an I/O layer that answers what the test says: one write and no second one after a failure, the handle is always closed, only "no such file" sends the caller on to the save by .tmp and rename.
- **The wait of a periodic save** (`SaveGate`): what must be right after a restart is saved once the file's last write is 5 minutes old; readings alone wait for an hour after that write and 5 minutes after the first of them; nothing is held before the file was written once; the clock's wrap after 49.7 days changes nothing. The lines of `loop()` around the gate are run for a day, in master's form and in the form pull request 331 gives them.
- **A reading that may not wait.** The caller can tell the gate that one of the readings must not wait for the hour (the sketch does for a report that ends a long silence, `behindBy`). It then goes to the chip 5 minutes after the first reading arrived, so the parts of the report still go together, and at the gate's next look when readings have already waited that long. The gate asks at most once per look, and not at all before the file's first save or when something that must be right after a restart changed.
- **A save made at once** (a snooze, a removal) lowers the file's flag. A flag left up after such a save makes the loop write the same contents once more when the wait ends, and a report in two parts that begins just before that end is then saved in two saves an hour apart. The lines of `loop()` are run both ways.
- **The wait after a save that failed** (`Retry`).

`flash_save_posix_test.cpp` runs the one-step save through the header's own I/O macros, as the Opta build has them, on files of the PC. It pins the flags of the open: a file that is there is written whole, also when the new contents are shorter, and a file that is not there is not made.

`flash_save_fields_test.cpp` reads the text of the server sketch. Two functions of the sketch decide what may not wait: a change of a field that `sensorRegistryKeyHash()` or `clientMetadataKeyHash()` reads is saved at the next 5-minute save. Two others decide what is saved: `saveSensorRegistry()` and `saveClientMetadataCache()`. Each pair names its fields in two places. A field that is added to a save function and not to its hash would wait like a reading when it changes, up to an hour in the registry and up to six in the metadata, and a restart in that time would take the change back without a sign. The test fails:

- for a saved field that its hash does not read and that the test does not name as a reading. The message says what to decide: a field that a restart must not take back (a name, a setting, an alarm state, a time that a decision goes by) goes into the hash, and one that the client's next report brings again goes into the test's list of readings;
- for a field that a hash reads and that is not saved, or saved only in whole seconds, and for a reading that a hash reads;
- when a client's supply voltage or its signal bars are read by the hash other than as "known or not" (their values are readings), or by another question than the one that decides their write;
- when one of the four functions has a shape the test does not know. The test then has to be taught the new shape.

The test may not pass because it sees less than is there, so it reads the four functions narrowly. Each is taken apart into its tokens (names, numbers, literals, signs): blanks, line breaks and comments mean nothing, a field named inside a literal is not a field that is used, and `'\0'` is not `'X'`. In each function the test reads the one loop over the records, statement by statement, and it knows only these statements:

- first the line that gets the record (`const SensorRecord &rec = gSensorRecords[i];`), then the line that leaves out a record that is not saved, the same line in both functions of a file;
- in a hash: `h.text(rec.field);`, `h.number(rec.field);`, `h.flag(rec.field);` and, for the two fields that are read as known or not, `h.flag()` of the question whether the field is set. Only these make a field one that the hash reads: the line that leaves out a record names the client's UID, and that alone does not put the UID in the hash;
- in a save function: `JsonObject obj = arr.add<JsonObject>();`, then writes, `obj["key"] = <value>;`, and `if (<condition>)`, with or without `else`, around writes.

A field counts as saved only when its value reaches the file whenever it is set. So the writes are read as closely, and what the test knows of a field it knows of that field alone: a form that is right for one field can leave out values of another.

- A write's value is `rec.field` (the field as it is) or one constant alone. `(uint32_t)rec.field` is known for the times that the test names as saved in whole seconds (`kRegistryInSeconds`, `kMetadataInSeconds`) and for no other field: of a level of 12.7 the cast would keep 12. Those times are written through the cast always, and a hash may not read one of them, because the file then holds less than the value the hash reads. Anything else can name a field and write something else, so it fails: `sizeof(rec.alarmActive)`, a field before a comma, a comparison, a sum, a call.
- A key is spelled plainly, without a backslash, and written once. `"\x6e"` and `"n"` are one key to the compiler, and the later write would take the earlier one's place in the file.
- A condition asks whether fields of the record are set, and for each field in one way only, which the test names together with what the field holds while it is not set (`kRegistrySetTests`, `kMetadataSetTests`): a text by `rec.field[0] != '\0'`, a client's place by `!= 0.0f`, its signal by `>= 0`. One such question, or several with `||` between them. Another field's question fails: `meta.longitude > 0.0f` would leave every place west of Greenwich unsaved, and `meta.signalBars > 0` a report of zero bars. So does `if (false)`, a flag of the program, a limit of its own and a condition on a field that the test names no question for. A hash reads a "known or not" field by the same question.
- Under a condition, a field's write is known when the condition asks whether that field itself is set: what is not set needs no write. Some fields are saved only together with something else (a time's value, the parts of one signal report), and the test names each of them with what it is saved with (`kRegistrySavedWith`, `kMetadataSavedWith`). Any other write under a condition fails, and so does one after an `else`: the alarm state's write moved under `if (rec.sensorMa > 0.0f)` would leave the alarm state unsaved while no reading is known.
- What a field is saved with can be several fields: a client's place is known while its latitude or its longitude is not 0, so the place's time is saved with both. A condition around such a write has to ask for each of them: under `if (meta.latitude != 0.0f)` alone the time of a place on the equator would be left out. And one condition around the write has to ask for just the fields that the test names. Where each asks for more, the sketch and the test's list do not say the same of the field: either the list names too little, and a later condition that left the unnamed field out would pass, or the sketch writes the field while it means nothing. That fails too, and the message gives both ways out.
- A field that only a condition names is saved when the condition is that field alone (`if (meta.staleDeletionPending)`) and a write is done whenever it holds: a flag, which that write tells of. A condition left behind without its write does not make its field a saved one, and neither does one whose only write stands under a further condition or after its `else`.

What such a form keeps of a field depends on the kind of member it is, and the test takes that from the record's struct (`struct SensorRecord {`, `struct ClientMetadata {`):

- Of a flag only "set or not" reaches the hash or the file. So `h.flag(rec.field);` and a condition alone count only for a member that is one `bool`. A number or a text that is read with `h.flag()` fails the test: it would stay in the list of hashed fields while a change of its value no longer changed the hash.
- `h.number(rec.field);` reads the bytes of the member itself, so it counts only for a member that holds its value there: a number, a `bool`, a `char`, or an array of these (`kValueTypes`), and not a pointer or a `String`. And not for a text (`char name[N]`): the file keeps a text up to its first zero byte, and `h.number()` reads the bytes after it as well. Two records with one label and different bytes behind it would give two hashes for one file, and a save would be done for nothing.
- `h.text(rec.field);` reads bytes up to the first zero byte, so it counts only for a text.
- `obj["key"] = rec.field;` holds the value of one number, of one `bool` and of a text (`char name[N]`). ArduinoJson writes an array of bytes as a text, up to its first zero byte, and `(uint32_t)` of an array is its address, so these fail.

The struct is read for this alone. A member of such a type is read only in a plain declaration: `float name;`, several names with commas between them, an array, a first value that is one constant. In a longer first value one compiler ends the declaration at a comma where another reads on, and a name after it would be taken for a member, so such a declaration fails.

The kind of a member is taken from the name of its type, so that name has to mean in the struct what it means everywhere. A record's struct may not declare a type: `using`, `typedef`, `struct`, `class`, `union`, `enum` or `typename` in it fails. After `using int32_t = char[24];` in the struct, a member `int32_t name;` is a text, and the test would read one number. The four functions may not declare a type either: after `using uint32_t = double;` in a save function, `(uint32_t)rec.field` keeps every digit and no longer the whole seconds. The test does not work out which name such a declaration gives, or from where to where, so each of these words fails wherever it stands in the code of a record's struct or of one of the four functions (in a comment or a text it is no code). They are all the words by which a struct or a function declares a type's name in the C++14 of the sketch's build (`-std=gnu++14`; C++20, and GCC with `-fconcepts`, know one more way, a lambda's type parameter named after a concept alone, and the build has neither). A base class or a `template <...>` ahead of a definition would bring the names of types in from outside: the first line of a struct or a function, read as a whole line that stands after `;` or `}`, admits neither. At the top level of the sketch a compiler refuses a second meaning for a number's name itself, because `<stdint.h>` has declared it before.

Anything else in such a loop fails the test: a second line that leaves out records, a `break`, a field read or written another way, a key written twice, a preprocessor line. So does the record's name other than as `rec.field` in that loop, the records' array in any other place than the line that gets the record, and the loop's index after that line (a record handed to another function, or reached another way, is out of the test's sight), and a hash that is fed, or left, outside its loop. The record's struct has to hold plain members, one after the other: a preprocessor line, a function, braces or a declaration of a type in it fail. And so does a function that a compiler may read another way than the test would: with a line that goes on in the next one after a backslash, a carriage return without a line feed, a NUL character, a raw string, a digraph, a trigraph, or a `$`, a backslash or a character outside ASCII in its code.

The four functions and the two structs are each looked for by their first line (`static void saveSensorRegistry() {`, `struct SensorRecord {`), and read only where the compiler takes that line as it stands: in code, at the top level of the sketch, outside of every `#if` block, after code that ends a declaration (`;` or `}`), and with the definition's closing brace outside of every `#if` block too. Where two parts of a `#if` block inside a definition each open or close a brace, the test fails: it counts the braces of every part and the compiler those of one, so it could take an earlier brace for the definition's last and leave what follows unread. There has to be exactly one. A function's line is `static `, its type and the name: a type with a brace, a `;` or a parenthesis in it is not taken, and neither is one that ends with `::` (`static void old:: saveSensorRegistry() {` defines the function of a namespace or of a struct). So an old copy of a function in a comment, in a text, in a macro of several lines, inside a struct or a namespace, or under `#if 0` is not read in place of the one in use: if the one in use is written in a way the test does not find, the test fails and says where the copy stands.

For this the test reads the whole sketch for what is code. Comments and what a string, a character literal or a raw string holds are none, a line whose first sign is `#` is a preprocessor line, and braces and `#if` blocks say what stands inside what. A few things it reads as GCC and clang do: a literal that does not end on its line ends with the line, and `1'000` is one number. It stops at the first thing that a compiler can read another way than it would:

- a backslash at a line's end (other than in a raw string, in a block comment unless `*` stands right before it, and at the end of a preprocessor line that goes on plainly, as a macro of several lines does), a carriage return without a line feed, a NUL character;
- a trigraph or a digraph for a brace, a backslash or `#`, and a `$`, a backslash or a character outside ASCII in the code;
- a raw string right after another literal's closing quote (`"a"R"(b)"`): GCC takes the `R` for the first literal's end, clang does not;
- a `#include` line that is more than `<name>` or `"name"` and a comment, with a name of letters, digits, `_`, `.`, `+`, `-` and single `/`: in a file's name a compiler reads quotes, `//` and `/*` as plain characters. The same for the name after `__has_include`, and `__has_include` outside of a preprocessor line;
- a `'` in a number or right after one where compilers do not end the number at the same place (`1'.5`, `1''a`, `1'e+5`: g++ 9, which is the nearest at hand to the GCC 7 of the Opta's build, a later GCC and clang do not all read these alike);
- a comment or a raw string that does not end, or that goes on from a preprocessor line into the next one;
- a `#if` block whose parts do not all leave the same number of braces open, a closing brace with none open, `#else` or `#endif` with no `#if` open.

A definition is looked for only before that place. If none is found there, the test fails with the line that stopped it.

The test carries its own cases, which run first: a small model of a hash and its save function, and changes to it in one place each. The mistakes among them have to fail with the right words, and the changes that are no mistakes have to pass. So a change to the reading that lets one of these through fails the suite.

What the test does not see: a function that the four call, another function that writes the same file, what a macro makes of the sketch's text (a macro that holds a brace, that takes a definition as its argument, or that gives one of a definition's words another meaning), what a file that the sketch includes holds, and what a save function does outside its loop, preprocessor lines there included (there it only may not name the record or the records' array, and not declare a type): the loop stands in a `#if` block of its function today, and the test does not ask whether the build takes that block. It does not read the loaders either: whether a restart reads back what was saved is not its question, nor whether a field that was left unwritten because it was not set comes back as not set. What a field holds while it is not set is said in the test by a person, as the readings are: the test holds every condition to that, and cannot tell whether it was said rightly. What a field is saved with is said by a person too: the test holds that list and the sketch's conditions to each other, and cannot tell when both are wrong in the same way. It does not ask how ArduinoJson spells a number (a `double` is written with nine decimal places at most, and with six when a `float` holds its value exactly). And it cannot tell whether a field was sorted rightly, only that it was sorted. A reading that the test names and the sketch does not save is no fault (`readingEpoch` is pull request 332's).

Each test is built twice, with ASan and UBSan at `-O1` and plain at `-O2`, and all six programs run. The sanitizer build makes a shorter long run of power cuts. The field test's sanitizer build also has the standard library's own checks on (`-D_GLIBCXX_DEBUG`): it reads the sketch by index, and a read outside of a text stops it there, also where ASan sees none.

## What the report shows

`make report` saves as often as a server does in a day and reads the erase counts from the chip. The day's numbers of saves are given, not worked out from the sketch: "quiet" stands for one client that reports a few times a day, "busy" for 20 clients that report all day.

| A day of saves | Folder changes of /fs a day | Years to 100,000 erases on each of its two blocks |
|---|---|---|
| master, quiet | 160 | 3.4 |
| this change, quiet | 20 | 27.4 |
| master, busy | 3,010 | 0.2 |
| this change, busy | 42 | 13.0 |

One FTPS backup of 11 files saved the marker file 405 times on master (1,013 erases on each of the two blocks) and saves it 29 times now (17 erases).

## What is not tested here

- Nothing in this suite runs on an Opta. How the real chip fails when a block is worn is not known. In the tests, a block that no longer takes a program makes LittleFS move the folder to fresh blocks, and the file system goes on.
- After a program error or a read error from the chip, LittleFS version 1 can be left unable to go on until the next restart, with any way of saving. `flash_save_test.cpp` says where (`afterFault`). The tests look at what is on the chip at that point, which is what the restart finds.
- The sketch's own code around the header (which files are saved in one step, which report may not wait, which of its routines save without asking the gate, the counters in `/api/system-status`) is not part of this suite. Of what counts as a reading, only the two lists of fields are checked, as said above.
