# Toml: TOML for y--

TOML documents on [toml++](https://github.com/marzer/tomlplusplus) 3.x: parse text or files, read with types, edit, write.

Install: `yenv install toml` (needs the toml++ package, e.g. `tomlplusplus-devel` / `libtomlplusplus-dev` / `tomlplusplus`; the build downloads toml++ 3.5.3 when none is installed). Windows has none, so it is downloaded there.

- `Toml.parse(text)`, `Toml.parse_file(path)` give a `Document`; `Toml.Document(dict?)` makes one from data; `doc.save(path)`.
- Paths: keys separated by dots, `[n]` for array elements (negative counts from the end), quotes for dotted keys: `server.ports[0]`, `server."odd.key"`.
- Typed reads with an optional default: `get_str get_int get_float get_bool get_date get_time get_datetime`. The default is also given by name: `doc.get_int("server.timeout", %fallback = 30)` (the parameter is called `fallback`, as `default` is a word of the language). A missing value gives the default (KeyError without one), a value of another kind raises TypeError. Dates and times are ISO text.
- `get(path)` returns plain data (dict, list, str, int, float, bool); `to_dict()`, `to_string()`, `to_json_text()`.
- `table(path)` and `array(path)` return `Table` / `Array` views; `Document` is a `Table`. A view names its place by path: after the place is removed it raises KeyError.
- Edit: `set`, `set_date`, `set_time`, `set_datetime`, `remove`, `append`; `Array.push insert clear push_date ...`.
- Errors: `ValueError` with `line N, column M` (and the file path for `parse_file`); `Toml.check(text)` returns `None` or `{message, line, column}`. `line(path)` / `column(path)` say where a value was written.
- Keys are kept in sorted order (toml++ stores tables in a sorted map); comments are not kept.

```ymm
import Toml

define function main(): {
    let doc = Toml.parse("title = \"demo\"\n[server]\nports = [80, 443]\n")
    println(doc.get_str("title"), doc.get_int("server.ports[1]"), doc.get_int("server.timeout", 30))
    doc.set("server.timeout", 5)
    println(doc.to_string())
}
```

Strict programs can import it (every signature is in `ylib.json`). Tests: `bash ../y-lib-kit/libtest.sh . ../y---lang`.

## Code of other projects

The library file contains toml++ 3.5.3 on every system (header-only, compiled in). It uses an installed toml++ 3 if CMake finds one, and downloads this release otherwise.

- toml++ 3.5.3. MIT licence: [LICENSE](https://github.com/marzer/tomlplusplus/blob/v3.5.3/LICENSE).
