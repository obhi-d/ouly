# OTN, OULY Text Notation

A small text language for data files that people edit and programs save. This page specifies the language, then how the
C++ library maps it to types.

```
// comment
struct Node { id, type, pos, params }

version = 1
nodes = [
  Node { 1, level_curve, [0, 0] }
  Node { 2, resample_path, [320, 0], { Spacing = 2.5, "Start Offset" = 0 } }
]
```

## Grammar

```
file   = [ entry { sep entry } ]
entry  = struct | field
struct = "struct" IDENT "{" IDENT { sep IDENT } "}"
field  = key "=" value
key    = IDENT | STRING
value  = NUMBER | STRING | IDENT | "true" | "false" | "null" | array | object
array  = "[" [ value { sep value } ] "]"
object = [ IDENT ] "{" [ item { sep item } ] "}"
item   = value | field
sep    = one or more of "," and NEWLINE
```

## Text

- A file is UTF-8. A byte order mark at its start is skipped. Outside of strings and comments only ASCII is allowed. The
  C++ reader does not check the UTF-8 inside a string; it hands the bytes over.
- NEWLINE is LF. Space, tab and CR are blanks and separate nothing, so CRLF files work.
- A comment goes from `//` to the end of the line, outside of strings. The NEWLINE behind it still counts.
- `IDENT = [A-Za-z_][A-Za-z0-9_]*`, except the reserved words `true`, `false`, `null`, `inf` and `nan`. A reserved word
  used as a key or an enum value is quoted; it cannot be a tag, a struct name or a declared field. `struct` is not
  reserved: it opens a declaration only at the top level and only when a name follows it on the same line.

### Separators

- Two entries or items need at least one `,` or NEWLINE between them. Repeated and trailing separators are allowed. A `,`
  before the first item of a list is an error.
- NEWLINEs mean nothing after `=`, after an opening bracket, before a closing bracket, and next to a `,`.
- A NEWLINE is not allowed between a key and its `=`, between `struct`, its name and its `{`, or between a tag and its
  `{`. A name with its `{` on the next line is two values.

### Strings

A string is on one line between double quotes. The escapes are `\n`, `\t`, `\"`, `\\` and `\uXXXX` with four hexadecimal
digits. A character above U+FFFF is a pair of surrogates, `\uD83D\uDE00`; half a pair is an error, as is any other
escape. Bytes below 0x20 cannot stand in a string as they are, not even a tab.

### Numbers

```
NUMBER = [ "-" ] DIGITS [ "." DIGITS ] [ ( "e" | "E" ) [ "+" | "-" ] DIGITS ]
       | "0x" HEXDIGIT { HEXDIGIT }
       | [ "-" ] "inf" | "nan"
```

- The integer part has no leading zeros. There is no `+` sign, no `.5` and no `5.`; hexadecimal has no sign and a
  lowercase `x`.
- A letter, digit, `_` or `.` directly behind a number is an error.
- A number without `.` and exponent, and hexadecimal, is an integer.

## Meaning

- **Struct lines** declare a tag and the order of its fields. A declaration holds from its line to the end of the file. The
  same name twice, or the same field twice in one line, is an error. A line has 1 to 256 fields.
- **Values without a name** take the names of the struct line in order. They come before all named items, and need a tag
  that is declared above. More of them than declared fields is an error.
- **A tag without a struct line** is fine while all items are named.
- **A field given twice** in an object is an error, whether by position or by name. So is a key given twice in a map.
- **A field left out** keeps the default of the program.
- **An unknown field** is a warning. Its value is skipped, but must be well formed. An unknown field of a struct line warns
  once, at the line, however many objects use it.
- **Nesting**: at most 128 open arrays and objects, in reading and in writing.
- **Positions** in errors and warnings are a line and a column, both from 1. The column counts bytes, a tab as one.

## C++ types

`ouly/serializers/otn.hpp` has `ouly::otn::from_string` and `ouly::otn::to_string`. The document is a struct or a map with
string keys; any other type does not compile and goes into a struct.

| C++ | OTN |
|---|---|
| `bool` | `true`, `false` |
| integers, `char` too | an integer that fits the type; `1.0` is an error |
| `float`, `double` | any number that fits the type |
| enum with an `ouly::convert` to a string | the name: bare when it is an IDENT, else quoted; both are read |
| any other enum | its integer |
| `std::string`, types that `ouly::convert` to a string | a string, always quoted |
| other `ouly::convert` types | the type they convert to |
| struct (`reflect()` or aggregate) | an object |
| map with string-like keys, also enums with names | an object; no tag needed |
| any other map | an array of `[key, value]` |
| vector, set, `soavector`, ... | an array |
| fixed array, tuple, pair | an array with at most as many elements |
| pointer, optional | the value, or `null` |
| `std::monostate` | `null` |
| variant, `ouly::runtime_type` | a tagged object, see below |
| type with `reader >> T&` and `writer << T const&` | what these operators handle |

- Reading a struct changes only the fields that are given, also when it is nested in another struct. Fixed arrays, tuples
  and pairs keep the elements that are not given. Containers, maps, pointers and optionals are replaced as a whole.
- On a struct the tag only finds the struct line. It is not compared with the type.
- A `std::string_view` field refers to the text of the document; a string with escapes is an error there.
- The names of keys and of enums with `cfg::mutate_enums` go through the string transform of the Config, as in
  `ouly::yml`. Tags do not.
- What an `ouly::convert` does with a name it does not know is up to it. If it throws, the error gets the position.

### Variants and runtime types

The tag names the type. A struct has its fields in the object. Every other type is the one field `value`:

```
shapes = [ edge { from = 1, to = 2 }, count { value = 5 }, text { value = "a" }, null ]
```

`struct count { value }` makes `count { 5 }` legal, like any struct line.

- The tag of a variant's alternative is `ouly::index_transform<Variant>::from_index` when that is an IDENT, else the
  `struct_name` of the type, else `_` and the index, as in `_0`. `null` is the `std::monostate` alternative and an error
  without one.
- The tags of an `ouly::runtime_type` come from the `ouly::otn::type_registry` passed to the call. `null` is an empty one.

### Writer

The same object always gives the same text; hash containers whose keys can be compared are sorted by them.

- A type with an `ouly::otn::struct_name` is written by position, with all its fields. Fields whose names are no IDENT
  follow with their names. Inside a variant or runtime type the struct line has the tag of the alternative. When two types
  want the same struct line with other fields, the later one is written with names. Every other struct is written with
  names, and so is the document itself.
- The struct lines come first, in the order of their first use, then an empty line, then the fields.
- An array or object is on one line when that line stays within 120 columns. Otherwise each item has its own line,
  indented by two, without commas. An array with an object in it always has an item per line. An array of only numbers,
  strings and other scalars fills its lines.
- Floats have the fewest digits that read back as the same value of their type, without an exponent from 1e-5 up to 1e15.

A reader accepts any layout; another writer need not copy this one.

### Without reflection

`ouly/dsl/otn.hpp` has the `ouly::otn::reader`, which returns one event at a time, and the `ouly::otn::writer`. The reader
checks the syntax and gives values by position the names of their struct line. It does not look for a field given twice
and for unknown fields, since it does not know the type. `read_value` and `write_value` go from there back to reflected
types.

## Left out

- Types and defaults in struct lines: they belong to the program, and a copy in every file goes stale.
- Imports, anchors and expressions: a file is read without any other file and holds plain data.
- Dates: a string or a number does.
- Multi-line strings and block comments: every line can be read on its own, and an unclosed quote is found on its line.
- Comments are not kept: a file that a program saves loses them.
