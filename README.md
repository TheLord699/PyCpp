# **PyCPP — Pythonic Syntax, Native C++ Power**

[![OctoCounts](https://api.octocounts.com/badge/TheLord699/PyCpp/branch/master)](https://octocounts.com/github/TheLord699/PyCpp/tree/master)

**Write like Python. Compile like C++. Run at native speed.**

PyCPP is a statically typed, indentation-based programming language that compiles directly to modern C++20 or later.

It combines Python's simplicity and readability with C++'s performance, control, and flexibility, without requiring a runtime or garbage collector.

The goal is simple: **Everything C++ can do, PyCPP should be able to do — with cleaner, more Pythonic syntax.**

# Quick Start

Get started with PyCPP in a few minutes.

PyCPP translates `.pycpp` source files into modern C++ and then compiles them into native executables using GCC, Clang or MSVC.

## 1. Prerequisites

Before building PyCPP, make sure you have the following installed:

- **Git** — to clone the repository.
- **CMake** — to configure and build the project.
- **C++ compiler** — GCC (g++), Clang (clang++), or Microsoft Visual C++ (MSVC).
- **Python 3** (optional) — only needed to run the regression tests (`PyCpp/tests/run_tests.py`).

Make sure your chosen C++ compiler and CMake are accessible through your system PATH.

For Windows GCC builds, you need a working MinGW-w64 installation.

On macOS, install Apple Command Line Tools with `xcode-select --install` to get Clang and the macOS SDK. Install CMake separately (for example, `brew install cmake`).

## 2. Download PyCPP

Clone the repository and enter its directory:

```bash
git clone https://github.com/TheLord699/PyCpp.git
cd PyCpp
```

## 3. Build the PyCPP compiler

Choose the build configuration that matches your platform and compiler.

**Windows (GCC / MinGW):**

```bash
cmake --preset windows-gcc-release
cmake --build --preset windows-gcc-release
```

**Windows (MSVC):**

```bash
cmake --preset x64-release
cmake --build --preset x64-release
```

**Linux (GCC):**

```bash
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
```

**macOS (Clang):**

```bash
cmake --preset macos-release
cmake --build --preset macos-release
```

These commands configure and build the PyCPP compiler itself in Release mode.

After building, locate the generated `pycpp` executable and add its directory to your system PATH if you want to run it from any directory.

Alternatively, you can invoke it directly using its full path.

## 4. Write your first PyCPP program

Create a file named `hello.pycpp`:

```python
def main() -> int:
    print("Hello from PyCPP")
    return 0
```

PyCPP uses Python-inspired syntax, but unlike Python, all variables and function signatures are statically typed.

## 5. Compile and run

**Using Clang:**

```bash
pycpp hello.pycpp --compiler clang
```

**Using GCC:**

```bash
pycpp hello.pycpp --compiler gcc
```

**Using MSVC (Windows):**

```bash
pycpp hello.pycpp --compiler msvc
```

The compiler will:

1. Parse your PyCPP source code.
2. Perform type checking and semantic analysis.
3. Generate equivalent modern C++ code.
4. Invoke the selected C++ compiler.
5. Produce and execute the native program.

Expected output:

```text
Hello from PyCPP
```

PyCPP returns the exit code of the program it executes.

The very first run with GCC or Clang takes a few seconds longer: PyCPP precompiles its runtime header once and reuses it from then on (see [Precompiled runtime header](#154-precompiled-runtime-header)).

## 6. Compiler selection

You can explicitly choose which C++ compiler PyCPP uses:

| Argument          | Compiler                     |
| ----------------- | ---------------------------- |
| `--compiler clang` | Clang / clang++                   |
| `--compiler gcc`  | GCC / g++                    |
| `--compiler msvc` | Microsoft Visual C++         |
| No argument       | Automatic platform selection |

Automatic selection defaults to MSVC on Windows, Clang on macOS, and GCC on Linux.

If the selected compiler cannot be found, PyCPP reports an error rather than silently switching to another compiler.

**That's it!** You have successfully built the PyCPP compiler and compiled your first PyCPP program into a native executable.


# **1. Core Features**

- Python-inspired syntax with C++ semantics.
- Fully static type system.
- Direct compilation to native C++.
- No virtual machine or runtime overhead.
- Automatic standard library header detection.
- Native STL integration.
- Headerless development — no `.h` or `.hpp` files.
- Full C/C++ interoperability.
- Memory you control: plain values, RAII cleanup with `__del__`, the smart pointers `box[T]`, `shared[T]` and `weak[T]`, explicit moves with `move(x)`, and raw `mem.alloc`/`mem.free` when you need them.
- Compile-time lifetime checks: use after move, use after free, double free, dangling pointers, collections changed while being looped over, leaks; optional strict borrow checking (`--borrow-check`).
- Templates and compile-time evaluation.
- Python-like imports and modules.
- Flexible function argument passing.
- Native classes, structs (with methods and operators), enums, and inheritance.
- Debugging at the PyCPP source level with gdb, lldb or Visual Studio (`pycpp debug`).
- Fast rebuilds: a precompiled runtime header and a per-module object cache.

# **2. Syntax**

PyCPP uses indentation to define blocks instead of braces `{}` and semicolons `;`.

It aims to feel familiar to Python developers while maintaining predictable C++ semantics.

Supported syntax:

- `def` — functions. The return type is optional: a function without `-> T` returns nothing, exactly as if it were written `-> void` (`-> void` and `-> None` stay valid, just unnecessary).
- `class` — classes.
- `struct` — data structures.
- `if`, `elif`, `else` — conditional statements.
- `for`, `while` — loops.
- `break`, `continue`, `return` — flow control.
- `assert` — runtime check with an optional message: `assert x > 0, "x must be positive"`. Compiles to C++ `assert` (disabled by `NDEBUG`).
- Conditional expressions: `label: str = "odd" if n % 2 == 1 else "even"`.
- Membership tests: `x in items` / `x not in items` (list, dict and set membership, substring test for `str`).
- Number literals: hex (`0xFF`), binary (`0b101`) and exponent floats (`1.5e3`). `bin()`, `oct()` and `hex()` return Python-style strings such as `"0b101"`.
- Python arithmetic: `/` is true division (`7 / 2` is `3.5`), `//` floors (`-7 // 2` is `-4`), `%` takes the sign of the divisor, and `**` on integers stays an integer. Dividing by zero stops the program with `ZeroDivisionError`.
- Triple-quoted strings (`"""..."""`, `'''...'''`, also with `r`, `f` and `rf`) may span lines. A string that is a statement on its own is a docstring and is ignored. Adjacent literals join (`("abc" "def")`).
- `and` / `or` on two values of the same type return one of them (`name or "anon"`); an empty `str`, `list`, `dict` or `set` is false.
- Indexing or iterating a `str` gives 1-character strings (`s[0] + s[1]` is `"ab"`); `c: char = s[0]` still gives a `char`.
- `print()` writes Python-style text: `True` / `False`, floats such as `3.0` and `0.1`, and `[1, 2]` / `{'a': 1}` for containers.
- `list()`, `dict()` and `set()` create empty collections, typed by the declaration: `d: dict[str, int] = dict()`.
- f-strings with Python's format specs: `f"{name!r:>10} {price:8.2f} {count:,} {flags:#x} {ratio:.1%} {total=}"`. `{{` and `}}` are literal braces.
- Comprehensions: `[x * x for x in xs if x > 0]`, `{k: len(k) for k in words}`, `{n % 3 for n in nums}`, nested `for` clauses, and generator expressions passed to a call: `sum(x * x for x in xs)`.
- `lambda a, b: a + b` (captures by reference; a lambda that is returned or stored in a member captures by copy).
- Python methods of `str`, `list`, `dict` and `set` (`s.upper()`, `line.split(",")`, `"-".join(words)`, `xs.pop()`, `d.get(k, 0)`, ...), see [Collections](#9-collections).
- `super()`: `super().__init__(...)` (as the first statement of `__init__`) and `super().method(...)`, see [Classes](#7-classes-and-object-oriented-programming).
- `async def` / `await`: an async function starts running on its own thread when it is called and returns a task; `await task` waits for the result and re-raises its exception (`await` is also allowed in `main()`, where it simply blocks). The arguments are copied into the task, so pass a `shared[T]` rather than `&T` or `box[T]`. This is thread-based concurrency, not coroutines: protect shared data yourself.
- Generators: a function that contains `yield` / `yield from` returns the list of everything it yielded. Declare it `-> Iterator[int]` (or `-> list[int]`). It runs eagerly, so an endless generator never returns.
- Decorators: `@staticmethod` (no `self`; call it as `Counter.make(4)`), `@classmethod` (the first parameter `cls` is the class itself: `cls(n)` builds an instance, `cls.other()` calls a static or class method), `@abstractmethod` (the method becomes pure virtual and its body is ignored; creating an object of a class that still has one is error E0126), `@override` and `@final` (checked: E0127 when nothing is overridden, E0128 when a `@final` method or class is overridden or inherited), `@nodiscard` (W0012 when the result is ignored), `@deprecated` (W0013 at every call), `@noreturn` (a call ends the path, so no missing-return warning); these three also work on plain functions; and `@total_ordering` on a class (generates `__le__`, `__gt__` and `__ge__` from `__lt__` and `__eq__`), and `@dataclass` on a class (generates `__init__` from the typed fields, plus `__eq__` and `__str__` unless you define them; a field with a default may not be followed by one without). `@property` and decorators with arguments are rejected with an explanation.
- `global`, `nonlocal`, the walrus operator `:=` and decorators other than those listed above are not supported; the error message suggests the PyCPP alternative where there is one (a list instead of a generator, ...).
- `struct` methods and operators from special methods (`__add__`, `__eq__`, `__getitem__`, ...), on structs and classes: see [Structs](#8-structs).
- `enum` types: see [Enums](#81-enums).
- Slicing: `xs[1:3]`, `xs[-2:]`, `s[::-1]`, `xs[::2]` on lists and strings, with Python's rules for negative, missing and out-of-range bounds. Slice assignment `xs[1:3] = [7, 8, 9]` can grow or shrink a list; an extended slice (`xs[::2] = ...`) needs exactly as many values. A step of 0 raises `ValueError`. See [Slicing](#slicing).
- `del xs[i]`, `del xs[1:3]`, `del d[key]` (several targets: `del d["a"], d["b"]`). A missing key raises `KeyError`, an index out of range `IndexError`.
- Chained comparisons: `0 <= i < n`, `a < b <= c`. As in Python, each operand is evaluated once and evaluation stops at the first comparison that is false.
- Sequence operators: `[1] + [2, 3]`, `[0] * n`, `"-" * 40`, `3 * "ab"`, `xs += ys` (extends in place), `s *= 2`.
- Set operators: `a | b`, `a & b`, `a - b`, `a ^ b`, and `<=` / `<` / `>=` / `>` as subset and superset tests (as in Python, not C++'s lexicographic order).
- `"{} has {:.1f} hp ({!r})".format(name, hp, name)`: `str.format` with automatic (`{}`) or numbered (`{0}`) fields, `!r` / `!s` and the same format specs as f-strings. Named fields (`{name}`) are not supported; use an f-string.
- Unpacking a list: `key, value = line.split("=")`. The number of values is checked when the program runs (`ValueError: not enough values to unpack (expected 2, got 1)`).
- `x is None` / `x is not None` test a pointer; `a is b` is true when both are the same object (the same pointer, or the same variable).
- `round(x)` rounds half to even and returns an `int` (`round(2.5)` is `2`); `round(x, n)` rounds to `n` decimal places exactly as Python does (`round(2.675, 2)` is `2.67`), and a negative `n` rounds to tens, hundreds, ...
- `**` with a float operand gives a float (`2.5 ** 2` is `6.25`); `2 ** -1` is `0.5`. An integer raised to a negative integer that is only known when the program runs raises `ValueError` (an integer result cannot hold `0.5`).
- `int(text, base)`: `int("ff", 16)`, `int("0b101", 0)`, with Python's prefixes and `_` digit separators.
- `exit(code)` / `quit()` end the program with that exit code.
- Functions may be named like built-ins (`def log(msg: str)`, `def read(self)`, `def filter(...)`, `from util import round`). As in Python, your definition replaces the built-in in that module.
- `pycpp` exits with the exit code of the program it ran.
- `for ...: ... else:` runs the else block when the loop ends without `break` (nested loops each have their own).
- `**kwargs`: `def f(a: int, *rest: int, **opts: int)` collects extra `name=value` arguments into a `dict[str, int]`; `f(1, 2, x=3)` and `f(1, **d)` both work. Parameters before `*args` / `**kwargs` cannot be skipped when those receive values.
- `xs.sort(key=len, reverse=True)`: stable, like Python's. `key` is a function, a lambda, or `len` / `abs` / `str` / `int` / `float` / `ord`. <!-- fix.py3:docs-new -->
- Keyword arguments: `box(2, d=4)`, `Player(hp=5, name="a")` are reordered at compile time (keywords must cover every parameter up to the last one given). `*args: int` collects extra positional arguments into a `list[int]`.
- `print(a, b, sep="-", end="")`, `enumerate(xs, 1)`, `zip(a, b, c)`, `min(xs, key=len)`, `max(...)`, `sorted(xs, key=f, reverse=True)`, `isinstance(x, Dog)` and `isinstance(x, (int, float))`.
- `while ...: ... else:` runs the else block when the loop ends without `break`.
- `with Res() as r:` calls `r.__enter__()` and, however the block ends, `r.__exit__()` (no arguments); `r` is the value `__enter__()` returns, or the object itself when `__enter__` returns nothing. Several items (`with A() as a, B() as b:`) exit in reverse order. <!-- fix.py3:docs-with -->
- `type(x)` prints like Python (`<class 'int'>`), has `.__name__` and can be compared: `type(a) == type(b)`. `any(...)`, `all(...)` (also with generator expressions) and `repr(x)` are built in.
- Exceptions: `try` / `except` / `else` / `finally` and `raise`.
  ```python
  def main() -> int:
      try:
          n: int = int("abc")
      except (ValueError, TypeError) as e:
          print(e)
      finally:
          print("done")
      return 0
  ```
  Built-in exceptions: `Exception`, `ArithmeticError`, `ZeroDivisionError`, `OverflowError`, `LookupError`, `IndexError`, `KeyError`, `ValueError`, `TypeError`, `RuntimeError`. Define your own with `class MyError(Exception):`; a leading `str` parameter of its `__init__` becomes its message. Errors such as `int("abc")` and `1 / 0` raise catchable exceptions; uncaught, they print `ValueError: message` and exit with code 1. A variable declared inside a `try` body is not visible after it, so declare it before the `try`.

Example:

```python
def main() -> int:
    age: int = 18
    if age >= 18:
        print("Adult")
    else:
        print("Minor")
    return 0
```

The compiler automatically handles C++ syntax generation.

### Reserved words

Besides Python's keywords, these words are reserved and cannot be used as variable, parameter or function names: `struct`, `use`, `template`, `typename`, `constexpr`, `unsafe`, `defer`, `match`, `case`, `void`, `auto`, `char`, `double`, `string`, `vector`, `array`, `NoneType`, `exec`, `eval`, `compile`, and the type names `int`, `float`, `bool`, `str`, `list`, `dict`, `set`, `tuple`, `i32`, `i64`, `f32`, `f64`.

Names of built-in functions (`len`, `max`, `log`, `read`, `format`, `id`, `move`, `box`, ...) are **not** reserved: they can be used for variables (local or module-level), parameters, functions and methods; the user's definition then hides the built-in, as in Python. `enum` and `link` are only keywords where they start an enum or a link line.

C++ keywords that PyCPP does not reserve (`new`, `delete`, `default`, `switch`, `union`, `register`, `explicit`, `namespace`, `static`, `public`, ...) can be used as names for variables, parameters, functions, methods, members, classes and enum members. The generated C++ spells them with a trailing underscore (`new_`), and error messages show the name you wrote. A name that already looks like that (`new_`) is fine too: it is emitted as `new__`, so two different names never become the same C++ name.

A few C++ words are passed through to C++ as they are and cannot be names: `this`, `const`, `enum` (outside of an enum declaration it is rarely useful), `true`, `false`, `nullptr`, `long`, `short`, `signed`, `unsigned`, `volatile`, `sizeof`, `decltype`, `typeid`, `noexcept` and the `*_cast` words.

# **3. Type System**

PyCPP is fully statically typed.

Every function parameter and return type has an explicitly declared type. A local variable can be declared with a type (`count: int = 0`) or, as in Python, just assigned (`count = 0`), in which case it gets the type of its value (see [Type inference](#type-inference)).

Supported types:

| PyCPP    | C++ equivalent |
| -------- | -------------- |
| `int`    | `int`          |
| `i8`     | `int8_t`       |
| `i16`    | `int16_t`      |
| `i32`    | `int32_t`      |
| `i64` | `int64_t` |
| `u8` | `uint8_t` |
| `u16` | `uint16_t` |
| `u32` | `uint32_t` |
| `u64` | `uint64_t` |
| `float`  | `float`        |
| `double` | `double`       |
| `f32`    | `float`        |
| `f64`    | `double`       |
| `bool`   | `bool`         |
| `char`   | `char`         |
| `str`    | `std::string`  |
| `void`   | `void`         |

`float` is a 32-bit C++ `float`, and a float literal assigned without a type (`ratio = 0.5`) makes a `float`. Use `double` (or `f64`) when you need Python's 64-bit precision: `ratio: double = 0.1`.

`int` is a 32-bit C++ `int`, unlike Python's unlimited integers. A result above about 2.1 billion overflows, and in C++ that is undefined behaviour: in an optimised build it can even turn a loop into an endless one. Use `i64` for large values (`total: i64 = 0`, `k: i64 = i * 7919`).

Additional types:

- `list[T]` — `std::vector<T>`.
- `dict[K, V]` — `pycpp::dict<K, V>` (a hash map that keeps insertion order; see [Collections](#9-collections)).
- `set[T]` — `std::set<T>`.
- `tuple[A, B, ...]` — `std::tuple<A, B, ...>`.
- `*T` — pointer to T.
- `&T` — reference to T.
- `const &T` — immutable reference to T.

Type safety is enforced at compile time. Initialising a variable, assigning, or returning a value of an incompatible type is a **compile error** and stops the build. Arithmetic types convert implicitly, exactly as in C++. Suspicious-but-legal code (for example a mismatched operator) produces a warning and does not stop the build.

Integer literals are 64-bit: a literal that fits in `int` has type `int`, a larger one (up to `9223372036854775807`) has type `i64`. Storing a literal that does not fit (`x: int = 3000000000`) is an error.

### Type inference

Inside a function, assigning to a name that is not declared yet declares it, with the type of the value:

```python
def main() -> int:
    count = 0                 # int
    ratio = 7 / 2             # double (true division)
    name = "Ann"              # str
    scores = [90, 85]         # list[int]
    ages = {"Ann": 31}        # dict[str, int]
    player = Player("Ann")    # Player
    count = "many"            # error[E0104]: mismatched types: expected int, found str
    return 0
```

The variable is visible in the block it was first assigned in, like a declared one; a variable first assigned inside an `if` is not visible after it (the error says where it was declared). Values without an element type, such as `[]`, `{}`, `list()` or `None`, cannot be inferred: declare those (`items: list[int] = []`).

### What is checked

- Calls of functions, methods and constructors (`Player("Ann")` against `Player.__init__`): the number of arguments and their types, including calls into imported modules (modules are analysed after the modules they import).
- Calls of methods that do not exist on a class, or on `str`/`list`/`dict`/`set` (`name.uper()` suggests `upper`).
- The return type of methods, so `label: str = account.deposit(5)` is an error when `deposit` returns `int`.
- That every path through a function with a return type returns a value (`W0003`). Paths that end in `raise`, `exit()`, or a `while True:` loop without `break` need no return.
- True division where an integer is expected (`W0008`): `/` always produces a float, so `half: int = n / 2`, `return n / 2` from an `int` function, passing `n / 2` to an `int` parameter, `xs[n / 2]` and `x /= 2` on an integer warn. Use `//`.

# **4. Function Argument System**

PyCPP provides Python-like function calls with the ability to access lower-level C++ argument semantics.

The objective is to make ordinary function calls simple while allowing developers to control exactly how objects are passed.

### **4.1 Default passing**

```python
def print_player(player: Player) -> void:
    print(player.name)

def main() -> int:
    player: Player = Player("Alex", 100)
    print_player(player)
    return 0
```

Developers don't need to manually specify pointers or references for every function call.

The declared parameter type determines the passing semantics.

### **4.2 Reference passing**

Use `&T` when a function needs to modify an existing object.

```python
def damage_player(player: &Player) -> void:
    player.health -= 10

def main() -> int:
    player: Player = Player("Alex", 100)
    damage_player(player)
    return 0
```

The object is passed by reference rather than copied.

### **4.3 Immutable references**

Use `const &T` when a function needs to inspect an object without modifying it.

```python
def inspect_player(player: const &Player) -> void:
    print(player.name)
    print(player.health)
```

This is particularly useful for large objects.

### **4.4 Pointer passing**

Use `*T` for explicit pointer access.

```python
def update_player(player: *Player) -> void:
    player.health -= 10
```

Pointers allow developers to perform lower-level operations when needed.

### **4.5 Pointer-to-pointer**

PyCPP also supports multiple pointer levels.

```python
def change_pointer(player: **Player) -> void:
    ...
```

### **4.6 Generic functions**

PyCPP supports C++ templates through Pythonic generic syntax.

```python
def print_value[T](value: T) -> void:
    print(value)

def main() -> int:
    print_value(100)
    print_value("Hello")
    print_value(3.14)
    return 0
```

Each call is type-checked at compile time.

### **Argument syntax summary**

| Syntax                         | Meaning                              |
| ------------------------------ | ------------------------------------ |
| `value: T`                     | Value parameter                      |
| `value: &T`                    | Mutable reference                    |
| `value: const &T`              | Immutable reference                  |
| `value: *T`                    | Pointer                              |
| `value: **T`                   | Pointer to pointer                   |
| `value: T` in generic function | Template parameter when T is generic |

**Design principle:** Python-like simplicity by default, C++-level control when requested.

# **5. Memory Management**

PyCPP has no garbage collector. Every object has an owner, and it is destroyed when its owner goes away — at the end of its block, when the variable gets a new value, or when the box holding it is emptied. That is ordinary C++ (RAII), with Python-like syntax on top and compile-time checks that catch the classic mistakes.

| You want | Write | C++ |
| --- | --- | --- |
| a value with one owner, kept inline | `e = Enemy("orc", 10)` | `Enemy e(...)` |
| a heap object with **one owner** | `e = box[Enemy]("orc", 10)` | `std::unique_ptr<Enemy>` |
| a heap object with **several owners** | `s = shared[Texture]("grass.png")` | `std::shared_ptr<Texture>` |
| to **observe** a shared object without keeping it alive | `w: weak[Texture] = s` | `std::weak_ptr<Texture>` |
| to **lend** an object to a function | `def f(e: &Enemy)` / `def f(e: *Enemy)` | `Enemy&` / `Enemy*` |
| to **hand over** a value | `move(x)` | `std::move(x)` |
| cleanup code | `def __del__(self):` | the destructor |
| full manual control | `mem.alloc[T](args)` / `mem.free(p)` | `new` / `delete` |

### **5.1 Automatic cleanup: `__del__`**

A class with `def __del__(self)` runs it exactly once, when the object goes away: at the end of the block that holds it, when the variable is reassigned (the old value is cleaned up first), when its `box` is emptied or freed, or when the list holding it is destroyed. This makes resources impossible to forget:

```python
class File:
    def __init__(self, name: str):
        self.name = name
        print("open", name)

    def __del__(self):
        print("close", self.name)

def main() -> int:
    log = File("game.log")
    if True:
        tmp = File("tmp.txt")
    # "close tmp.txt" has already happened here
    log = File("game2.log")         # closes game.log first
    return 0                        # closes game2.log
```

- In a class hierarchy, only the most derived `__del__` runs; it can call `super().__del__()` (which then runs once). A subclass without `__del__` inherits its base's.
- An exception that escapes `__del__` is reported (`Exception ignored in: File.__del__`) and ignored, as in Python.
- An object with `__del__` cannot be copied — a copy would clean up the same resource twice. Pass it as `&File`, or hand it over with `move(...)` (see 5.3). A class that holds such an object (or a `box`) is move-only too.
- A variable kept only for its cleanup is not reported as unused.
- Structs cannot have `__del__`: a struct is plain data that is copied freely. Use a class.

### **5.2 Smart pointers: `box`, `shared`, `weak`**

```python
class Enemy:
    def __init__(self, name: str, hp: int):
        self.name = name
        self.hp = hp

class Boss(Enemy):
    def __init__(self, name: str):
        super().__init__(name, 100)

def spawn(name: str) -> box[Enemy]:
    return box[Enemy](name, 10)         # the caller becomes the owner

def damage(e: *Enemy, n: int):          # borrows: the caller still owns it
    e.hp -= n

def main() -> int:
    a = box[Enemy]("orc", 10)           # std::make_unique<Enemy>("orc", 10)
    damage(a, 3)                        # a box is lent to a *Enemy or &Enemy parameter as is
    print(a, a.hp)                      # members through the box: a.hp, a.hit(); print shows the object
    enemies: list[box[Enemy]] = [box[Boss]("lich"), spawn("imp")]   # a box[Boss] is a box[Enemy]
    enemies.append(move(a))             # a is now None
    enemies.sort(key=lambda e: e.hp)
    a = None                            # assigning None frees what a box holds (here: nothing)

    tex = shared[Enemy]("ghost", 7)     # reference counted
    other = tex                         # two owners; freed when the last one lets go
    print(other.hp)
    watcher: weak[Enemy] = tex          # does not keep it alive
    s = watcher.lock()                  # a shared[Enemy], or None if it is gone
    if s is not None:
        print(s.name)
    return 0
```

- `box[T](args)` and `shared[T](args)` pass `args` to `T`'s `__init__` (checked like a constructor call). `None` is an empty pointer: `b is None`, `b = None`.
- A `box` can't be copied (`b2 = b1` is an error); `move(b1)` hands it over. A `shared` copies freely, adding an owner.
- A `weak[T]` has only `.lock()` and `.expired()`: lock it before using the object.
- Never `mem.free` a smart pointer — it frees itself.
- A file that uses `box`, `shared` or `weak` as a name of its own (`box = Rect(...)`) keeps `box[i]` an ordinary subscript; such a file can't use `box[T](...)`.

### **5.3 Move semantics: `move(x)`**

`move(x)` hands `x`'s value over instead of copying it — to a variable, a parameter, a container or a return value. It is cheap for big strings and lists, and it is how values with a single owner (`box`, classes with `__del__`) change hands. Afterwards `x` holds nothing useful (an empty list, `None` for a box) until it is given a new value; using it before that is a compile error:

```python
def consume(names: list[str]): ...

names = ["a", "b"]
consume(move(names))         # no copy
print(names)                 # error[E0116]: 'names' is used after its value was moved away
names = ["c"]                # fine: a new value
```

`return x` of a local moves it out automatically, and so does passing a temporary (`take(File("x"))`). Lambdas take their parameters without copying them, so `sort(key=lambda e: e.hp)` copies nothing; `max(xs, key=...)` gives the element itself, not a copy.

### **5.4 Lifetime checks**

These are always on. Each one reports a problem only when it is certain on every path through the code, so correct code — a move in one branch followed by a new value, a `break` right after changing a list — is never rejected.

| Code | Problem |
| --- | --- |
| E0116 | a variable used after `move(x)` (also when it was moved in the previous iteration of a loop) |
| E0117 | a single-owner value (`box`, class with `__del__`, or anything holding one) copied — including `list(xs)`, `sorted(xs)`, `xs + ys`, `d.get(k)` |
| E0118 | a pointer used after `mem.free` |
| E0119 | the same pointer freed twice |
| E0120 | a pointer or reference to a local returned, or stored in `self`/a global where it outlives the function (also the object of a local `box` lent as `*T`) |
| E0121 | a list, dict or set resized (`append`, `remove`, `pop`, `del`, ...) while a `for` loop goes through it |
| E0124 | a smart pointer misused (`mem.free(box)`, a `weak` used without `.lock()`) |
| W0011 | memory from `mem.alloc` that is never freed, returned or handed over — write `defer mem.free(p)` right after allocating, or use `box` |

### **5.5 Strict borrow checking: `--borrow-check`**

`pycpp --borrow-check main.pycpp` — or a line `# pycpp: borrow-check` in a file, for that file only — adds Rust-style rules on top: raw pointers and references only *lend* an object, and ownership must be visible in the types.

| Code | Rule |
| --- | --- |
| E0122 | one object passed to two reference/pointer parameters of a call where one can change it (`add_into(a, a)`, `a.merge(a)`) |
| E0123 | a borrowed pointer (a `*T` parameter, or `&param`) stored in a field, a container or a global — store a `shared[T]`/`weak[T]`, or take a `box[T]` |
| E0125 | a leak is an error, and passing a pointer to a function no longer counts as handing it over |
| E0120 | a pointer into a list (`p = &xs[i]`) used after the list was resized |

### **5.6 Manual memory**

`mem.alloc[T](args)` and `mem.free(p)` remain for full control — they are `new` and `delete`:

```python
def main() -> int:
    player: *Player = mem.alloc[Player]("Alex", 100)
    defer mem.free(player)          # freed at the end of the block, however it is left
    player.health = 100
    return 0
```

Pointers give you direct memory access. Taking an address (`&x`), dereferencing (`*ptr`), and assigning through a pointer (`*ptr = 100`) all work anywhere in the language, as does pointer arithmetic.

# **6. Control Flow**

PyCPP supports standard control flow with Python-like syntax.

```python
def main() -> int:
    for i in range(10):
        if i == 5:
            continue
        print(i)
    return 0
```

Supported:

- `if` / `elif` / `else`
- `for` and `while`, both with an optional `else:` block (runs when the loop ends without `break`)
- `break`, `continue`, `return`, `pass`
- `match` / `case`, with alternatives (`case 2 | 3:`) and the wildcard `case _:`
- `try` / `except` / `else` / `finally` and `raise`
- `with Resource() as r:` (calls `__enter__` / `__exit__`)
- `defer statement` (or a `defer:` block): runs when the enclosing scope exits, including on `return`
- `assert condition, "message"`
- `del xs[i]`, `del d[key]`, `del xs[a:b]`
- `unsafe:` blocks

`for x in d` over a dict gives its keys. `for ch in "text"` gives the characters of a string.

# **7. Classes and Object-Oriented Programming**

PyCPP supports classes, constructors, instance variables, and inheritance.

No manually managed header files are required.

```python
class Player:
    def __init__(self, name: str, health: int):
        self.name: str = name
        self.health: int = health

    def damage(self, amount: int) -> void:
        self.health -= amount

def main() -> int:
    player: Player = Player("Alex", 100)

    player.damage(20)

    print(player.health)

    return 0
```

Features:

- Constructors through `__init__`.
- Typed instance variables.
- Methods. A method overridden in a subclass is called through a base-class pointer too (`show(&b)` with `show(a: *A)` calls `B`'s method).
- Inheritance.
- Native C++ class generation.
- Automatic header management.
- `__str__` (used by `print`, `str()` and f-strings) and `__enter__` / `__exit__` (for `with`).

### Calling the base class: `super()`

`super().__init__(...)` constructs the base class. It must be the first statement of `__init__` (C++ builds the base before the derived class), and its arguments cannot use `self`. `super().method(...)` calls the base class's version of a method.

```python
class Entity:
    def __init__(self, pos: Vec2, size: float):
        self.pos: Vec2 = pos
        self.size: float = size

    def describe(self) -> str:
        return "entity"

class Player(Entity):
    def __init__(self, start: Vec2):
        super().__init__(start, 40.0)        # -> Player(Vec2 start) : Entity(start, 40.0)
        self.speed: float = 6.0

    def describe(self) -> str:
        return "player, an " + super().describe()   # -> Entity::describe()
```

It works the same for exception classes: `class AppError(Exception)` can call `super().__init__(message)`.

### **7.1 High-level vs low-level: what the compiler generates**

The same program in three forms: high-level PyCPP (Python-like defaults), low-level PyCPP (explicit references, pointers and manual memory), and the C++20 the compiler generates.

**High level — PyCPP (`main.pycpp`)**

```python
class Player:
    def __init__(self, name: str, health: int):
        self.name: str = name
        self.health: int = health

    def damage(self, amount: int) -> void:
        self.health -= amount

def main() -> int:
    player: Player = Player("Alex", 100)

    player.damage(20)

    print(player.health)

    return 0
```

**Generated C++20 from the high-level version**

Every module becomes a header (classes, structs, constants and function prototypes, inside a namespace named after the module) and a source file. Shown slightly abridged: without the `#line` directives that map C++ errors back to the `.pycpp` line, and without repeated `#include` lines (`--no-compile` writes the full files):

`main.h`

```cpp
#ifndef PYCPP_MAIN_H
#define PYCPP_MAIN_H

#include <iostream>   // added automatically: print()
#include <string>     // added automatically: str
#include <utility>    // added automatically: std::move

namespace pycpp_main {

class Player {
public:
    std::string name;
    int health;

    Player(std::string name, int health)
        : name(std::move(name)), health(health) {}

    void damage(int amount) {
        this->health -= amount;
    }
};

}

#endif // PYCPP_MAIN_H
```

`main.cpp`

```cpp
#include "main.h"
#include "pycpp_runtime.h"   // Python semantics: print formatting, exceptions, ...

using namespace pycpp_main;

int main() {
    Player player = Player("Alex", 100);

    player.damage(20);

    std::cout << pycpp::to_str(player.health) << '\n';

    return 0;
}
```

Output:

```text
80
```

**How each part translates**

| PyCPP                                   | Generated C++                                         |
| --------------------------------------- | ----------------------------------------------------- |
| `class Player:`                         | `class Player { public: ... };`                       |
| `self.name: str = name` in `__init__`   | Member `std::string name;` + constructor initializer  |
| `def __init__(self, name: str, ...)`    | Constructor `Player(std::string name, ...)`           |
| `def damage(self, amount: int) -> void` | Member function `void damage(int amount)`             |
| `self.health`                           | `this->health`                                        |
| `def main() -> int:`                    | `int main()`                                          |
| `player: Player = Player("Alex", 100)`  | `Player player = Player("Alex", 100);`                |
| `print(player.health)`                  | `std::cout << pycpp::to_str(player.health) << '\n';`  |
| Indentation                             | Braces `{}` and semicolons `;`                        |
| (nothing)                               | `#include` lines, detected by the Smart Include System |

Notes:

- Typed `self.x: T` assignments in `__init__` become class members, and are initialised in the constructor's initializer list rather than assigned in its body.
- A `str`, list or dict parameter taken by value is moved into the member (`std::move`) when `__init__` does not use it again, so constructing a `Player` costs no extra string copy.
- `self.x = <any expression>` in `__init__` declares the member with the type of that expression (`self.pos = Vec2(0, 0)`). An empty collection or `None` says nothing about the type, so it needs one: `self.items: list[int] = []`, `self.target: *Enemy = None` (error E0114 otherwise).
- Leaving the return type off (`def damage(self, amount: int):`) is the same as `-> void`. Writing `-> void` is optional. Returning a value from such a function is error E0105.
- `def main():` without a return type is fine: it becomes `int main()` and returns 0.
- Class members are `public` by default, matching Python's attribute access.
- `print()` writes `'\n'` rather than `std::endl`, so it doesn't force a flush on every call. `pycpp::to_str` formats values the way Python prints them (`True`, `3.0`, `[1, 2]`).
- The module's declarations live in `namespace pycpp_main`, so two modules can define the same names; `main()` itself stays global.

**Low level — PyCPP (`main_lowlevel.pycpp`)**

The same behaviour, written with the explicit argument and memory features from sections 4 and 5. It is still PyCPP source, not C++.

```python
class Player:
    def __init__(self, name: const &str, health: int):
        self.name: str = name
        self.health: int = health

    def damage(self, amount: int) -> void:
        self.health -= amount

def damage_player(player: *Player, amount: int) -> void:
    player.damage(amount)

def main() -> int:
    player: *Player = mem.alloc[Player]("Alex", 100)

    damage_player(player, 20)
    print(player.health)

    mem.free(player)

    return 0
```

**Generated C++20 from the low-level version** (the class in the header is the same, except for its constructor)

```cpp
// main_lowlevel.h (inside namespace pycpp_main_lowlevel)
    Player(const std::string& name, int health)
        : name(name), health(health) {}

// main_lowlevel.cpp
namespace pycpp_main_lowlevel {

void damage_player(Player* player, int amount) {
    player->damage(amount);
}

}

using namespace pycpp_main_lowlevel;

int main() {
    Player* player = new Player("Alex", 100);

    damage_player(player, 20);
    std::cout << pycpp::to_str(player->health) << '\n';

    delete player;

    return 0;
}
```

| High level | Low level | C++ (low level) |
|---|---|---|
| `name: str` (passed by value) | `name: const &str` (immutable reference) | `const std::string& name` |
| `player: Player = Player("Alex", 100)` | `player: *Player = mem.alloc[Player](...)` | `Player* player = new Player(...)` |
| `player.damage(20)` | `damage_player(player, 20)` taking `*Player` | `player->damage(20)` |
| `player.health` (safe access) | `player.health` (pointer access) | `player->health` |
| Destroyed automatically at end of scope | `mem.free(player)` called explicitly | `delete player;` |

Notes:

- `mem.alloc[T](args)` passes its arguments to the constructor (`new T(args)`); `mem.alloc[T]()` default-constructs.
- Both versions print `80` and behave identically. The low-level one leaves lifetime and access safety to the programmer: forgetting `mem.free` leaks the object, and using `player` after it would be undefined behaviour.
- The `const &str` constructor parameter copies the string into the member, since a reference can't be moved from the way a by-value parameter can.

# **8. Structs**

Structs are lightweight value types: fields filled in order, plus methods and operators. They are a good fit for game maths (vectors, rectangles, colours).

```python
struct Vec2:
    x: float = 0.0
    y: float = 0.0

    def __add__(self, o: Vec2) -> Vec2:
        return Vec2(self.x + o.x, self.y + o.y)

    def __mul__(self, k: float) -> Vec2:
        return Vec2(self.x * k, self.y * k)

    def __rmul__(self, k: float) -> Vec2:      # 2.0 * v
        return Vec2(self.x * k, self.y * k)

    def length_sq(self) -> float:
        return self.x * self.x + self.y * self.y

def main() -> int:
    pos = Vec2(1.0, 2.0)
    vel = Vec2(0.5, -1.0)
    pos += vel * 2.0                           # += comes from __add__
    print(pos.x, pos.y, (2.0 * vel).length_sq())
    return 0
```

Structs compile to native C++ structs (aggregates: `Vec2(1.0, 2.0)` fills the fields in order, `Vec2()` uses the defaults).

Features:

- Public, typed fields with optional default values.
- Methods (`self` works as in a class). A struct has no `__init__`; use a class when you need a constructor.
- Operators from special methods, as described in [Operators](#operators); they work the same way on classes.
- No inheritance.

### Operators

A class or struct implements Python's operators with special methods, and PyCPP turns each into a C++ operator:

| Method | Gives |
| --- | --- |
| `__add__` `__sub__` `__mul__` `__truediv__` `__floordiv__` `__mod__` `__pow__` | `a + b`, `a - b`, `a * b`, `a / b`, `a // b`, `a % b`, `a ** b` |
| `__radd__`, `__rmul__`, ... | the reflected form, `2.0 * v` (when the left operand is another type) |
| `__iadd__`, `__isub__`, ... | `a += b`; without one, `a += b` is `a = a + b` when `+` returns the same type |
| `__eq__` `__ne__` `__lt__` `__le__` `__gt__` `__ge__` | comparisons (`!=` also follows from `__eq__`) |
| `__neg__` `__pos__` `__invert__` | `-a`, `+a`, `~a` |
| `__and__` `__or__` `__xor__` | `a & b`, `a \| b`, `a ^ b` |
| `__getitem__` / `__setitem__` | `a[i]` and `a[i] = v` (also `a[i] += v`) |
| `__len__`, `__contains__`, `__bool__`, `__call__` | `len(a)`, `x in a`, `if a:`, `a(...)` |
| `__hash__` (with `__eq__`) | using the object as a dict key |
| `__str__` | `print(a)`, `str(a)`, f-strings |

The result type is the method's return type, so `def __mul__(self, o: Vec2) -> float` (a dot product) makes `v * w` a `float`.

Methods may be called on a `const &T` parameter (`def speed(v: const &Vec2)` can call `v.length_sq()`); assigning to its fields is still an error.

`self` used as a value (`return self`, `other.merge(self)`) is the object itself; `&self` is a pointer to it.

# **8.1 Enums**

```python
enum State:
    MENU = 1
    PLAYING
    PAUSED

def main() -> int:
    state = State.MENU
    match state:
        case State.MENU:
            state = State.PLAYING
        case _:
            pass
    print(state, state.name, state.value)      # State.PLAYING PLAYING 2
    for s in State:
        print(s)
    print(State(3))                            # State.PAUSED; State(9) raises ValueError
    return 0
```

A member without a value follows the previous one, and the first is 0 when it has no value (as in C++). Two members with the same value are aliases, as in Python. Enums compile to C++ `enum class`es: comparisons, `match`, dict keys and `int(state)` work, and an enum can be imported from another module like a class. A `match` whose cases are all enum members (or all integer literals), with no `break` in a case, becomes a C++ `switch`; an enum with two members of the same value (aliases) keeps the `if`/`else if` chain.

# **9. Collections**

PyCPP integrates directly with the C++ STL.

| PyCPP       | C++              |
| ----------- | ---------------- |
| `list[T]`   | `std::vector<T>` |
| `dict[K,V]` | `pycpp::dict<K,V>` |
| `set[T]`    | `std::set<T>`    |
| `tuple[A,B]`| `std::tuple<A,B>`|
| `str`       | `std::string`    |

A `dict` behaves like Python's: it iterates, prints and lists `keys()` / `items()` in **insertion order** (assigning to an existing key keeps its place; deleting and re-adding moves it to the end), `==` ignores order, and a repeated key in a literal keeps the last value. It is a hash map, so lookups take constant time (about 4x faster than the `std::map` used before, on a 2.3-million-operation benchmark). Keys can be numbers, strings, enums, tuples of those (`dict[tuple[int, int], str]` for grid coordinates), or classes and structs with `__hash__` and `__eq__`. A `set` is a `std::set` and iterates in sorted order.

Example:

```python
def main() -> int:
    numbers: list[int] = [1, 2, 3, 4, 5]
    for number in numbers:
        print(number)
    return 0
```

Dictionary iteration:

```python
players: dict[str, int] = {
    "Alex": 100,
    "Sam": 80
}

for name, health in players.items():
    print(name, health)
```

Comprehensions build collections in one expression:

```python
evens = [n for n in numbers if n % 2 == 0]
lengths = {name: len(name) for name in names}
```

### Methods of `str`, `list`, `dict` and `set`

These have Python's behaviour (a user class that defines a method with the same name keeps its own):

| Type   | Methods |
| ------ | ------- |
| `str`  | `upper` `lower` `strip` `lstrip` `rstrip` `split` `rsplit` `splitlines` `join` `replace` `find` `rfind` `index` `count` `startswith` `endswith` `isdigit` `isalpha` `isalnum` `isspace` `isupper` `islower` `title` `capitalize` `swapcase` `center` `ljust` `rjust` `zfill` `format` `removeprefix` `removesuffix` `rindex` `isdecimal` `isnumeric` |
| `list` | `append` `extend` `insert` `pop` `remove` `index` `count` `clear` `sort` `reverse` `copy` |
| `dict` | `get` `keys` `values` `items` `pop` `update` `clear` `copy` `setdefault` |
| `set`  | `add` `remove` `discard` `clear` `copy` `union` `intersection` `difference` `symmetric_difference` `issubset` `issuperset` `isdisjoint` `update` |

`xs.pop()` on an empty list raises `IndexError`, `xs.remove(x)` and `s.index(sub)` raise `ValueError` when nothing is found, and `d.pop(k)` raises `KeyError` for a missing key, as in Python. `d.get(k)` without a default returns the value type's default (`0`, `""`, ...) where Python returns `None`. The C++ members of these types (`size()`, `push_back()`, ...) remain available.

`{1, 2, 3}` is a set literal (`{}` is an empty dict; an empty set is `set()`). Indexing a dict with a missing key raises `KeyError`, as in Python; assigning (`d[k] = v`) inserts the key. A class that defines `__str__` can be printed, converted with `str()` and used in f-strings.

Tuples: `t: tuple[int, str] = (1, "a")`, `return a, b`, `t[0]` (literal index), and unpacking `lo, hi = min_max(xs)` or `a, b = b, a` (new names are declared with the tuple's element types). `print(t)` shows `(1, 'a')`. A list can be unpacked too, `a, b = line.split(",")`; its length is checked when the program runs.

### Slicing

```python
xs = [0, 1, 2, 3, 4, 5]
print(xs[1:3], xs[-2:], xs[::2], xs[::-1])   # [1, 2] [4, 5] [0, 2, 4] [5, 4, 3, 2, 1, 0]
word = "python"
print(word[:2] + word[3:])                    # pyhon
xs[1:3] = [9]                                 # [0, 9, 3, 4, 5]
del xs[::2]                                   # [9, 4]
```

Bounds behave as in Python: negative bounds count from the end, bounds past either end are clipped, and missing bounds mean "from the start" / "to the end" (in the direction of the step). A slice is a new list or string. Slice indices must be integers, and a string slice cannot be assigned to (strings cannot be changed in place).

### Sequence and set operators

```python
row = [0] * 3                  # [0, 0, 0]
grid = [[0] * 3 for _ in range(2)]
line = "-" * 20
both = [1, 2] + [3]            # [1, 2, 3]
both += [4]                    # extends in place
a = {1, 2, 3}
b = {2, 3, 4}
print(a & b, a | b, a - b, a ^ b, {1, 2} <= a)   # {2, 3} {1, 2, 3, 4} {1} {1, 4} True
```

A list literal in these expressions takes the declared type: `weights: list[float] = [0.0] * n` builds a `list[float]`.

The compiler automatically detects required standard library headers.

# **10. Templates**

PyCPP supports native C++ templates through Pythonic syntax.

Generic functions:

```python
def maximum[T](a: T, b: T) -> T:
    if a > b:
        return a
    return b
```

Generic classes:

```python
class Container[T]:
    def __init__(self, value: T):
        self.value: T = value
```

Templates compile into native C++ templates.

This allows compatibility with the STL and user-defined types.

# **11. Constexpr**

PyCPP supports compile-time constants through `constexpr`.

```python
constexpr MAX_PLAYERS: int = 100
constexpr PI: double = 3.141592653589793
```

These values are evaluated at compile time where possible.

# **12. Imports and Modules**

PyCPP uses Python-style imports for PyCPP source files.

```python
from player import Player
import game_utils
```

There is no requirement to manually create or include header files.

The compiler manages dependencies and generates the necessary C++ includes.

Import handling supports module aliases, dotted/package imports, `from ... import ...`,
relative imports within packages, and circular-import detection. Each imported module's
generated declarations are placed in a dedicated C++ namespace so separate modules can
safely define the same function or class name. Cyclic `from` imports are guarded while
headers are being generated; see `examples/imports` for the package, alias, duplicate
module-basename, and cycle examples.

# **13. C/C++ Interoperability**

PyCPP is designed to work alongside existing C and C++ libraries.

Developers can directly include external headers when necessary.

```python
use <iostream>
use <cmath>
```

This allows access to existing C++ functionality.

The objective is to avoid reinventing functionality that C++ already provides.

### Linking libraries

Like Odin's `foreign import`, a program says in its source which libraries it needs, so no linker flags are needed on the command line:

```python
use <sqlite3.h>
link "sqlite3"                                # -lsqlite3, or sqlite3.lib with MSVC
link "opengl32", "gdi32", "winmm" if windows  # only on that platform (windows, linux or macos)
link "framework:Cocoa" if macos               # a macOS framework
link "libs/libfoo.a"                          # a library file, relative to this .pycpp file
```

`link` lines may appear in any module; every library is linked once, in the order they are first named. `link` only starts a link line when a string follows it, so it is still an ordinary name everywhere else.

Some headers link their libraries by themselves, the way Odin's vendor packages do. `use <raylib.h>` alone is enough to build a Raylib game:

| `use` | Links |
| --- | --- |
| `<raylib.h>` | raylib, plus `opengl32 gdi32 winmm` on Windows (MSVC also `user32 shell32`), `GL m pthread dl rt X11` on Linux, the `CoreVideo IOKit Cocoa GLUT OpenGL` frameworks on macOS |
| `<GLFW/glfw3.h>` | glfw (`glfw3 opengl32 gdi32` on Windows), with OpenGL |
| `<sqlite3.h>` | sqlite3 |
| `<zlib.h>` | z |
| `<curl/curl.h>` | curl (`libcurl` with MSVC) |

`link "raylib"` knows Raylib's system dependencies on each platform: the single line `link "raylib"` expands to the whole set in the table above (likewise `link "glfw"` and `link "curl"`), so a program never lists `opengl32 gdi32 winmm` itself. Libraries named again (by another `link` line or by `use <raylib.h>`) are linked once. A line with a platform (`link "raylib" if windows`) applies only there. Run `pycpp file.pycpp -v` to see the final `Linking with:` line. `--no-auto-link` turns this table and the `link "raylib"` expansion off, so the names are linked exactly as written. `--linker-flags` is still accepted and is added after the libraries above, for anything else, for example a folder to search: `--linker-flags "-L./libs"`. A library that cannot be found is reported by name (`error[E0205]: linking failed: cannot find the library 'raylib'`).

# **14. Smart Include System**

PyCPP automatically detects which standard libraries are needed.

For example:

```python
numbers: list[int] = [1, 2, 3]
```

Automatically generates the required:

```cpp
#include <vector>
```

Developers don't need to manually manage standard library headers.

Only necessary headers should be included.

# **15. Compilation**

PyCPP compiles directly to modern C++.

**Compilation pipeline**

**PyCPP source**

main.pycpp

**PyCPP compiler**

Parsing · Type checking · Code generation

**Generated C++**

Modern C++ source

**Native executable**

Compiled using GCC, Clang or another supported compiler

PyCPP introduces no mandatory virtual machine or garbage collector.

Performance should be comparable to equivalent C++ code when the generated code and compiler optimizations are equivalent.

### **15.1 Choosing the C++ compiler**

The generated C++ can be built with GCC, Clang or MSVC. Select one with `--compiler`:

```bash
pycpp main.pycpp --compiler gcc      # GCC (g++)
pycpp main.pycpp --compiler clang    # Clang (clang++)
pycpp main.pycpp --compiler msvc     # Visual Studio (cl.exe), Windows only
pycpp main.pycpp                     # auto: msvc on Windows, clang on macOS, gcc on Linux
```

| Value | Compiler | Notes |
|---|---|---|
| `gcc` / `g++` | GCC (MinGW on Windows) | `g++` must be on `PATH`. |
| `clang` / `clang++` | Clang | `clang++` must be on `PATH`. |
| `msvc` / `cl` | Microsoft Visual C++ (Visual Studio 2022) | Uses `cl.exe` from `PATH`, otherwise loads `vcvars64.bat`. |
| `auto` | Platform default | `msvc` on Windows, `clang` on macOS, `gcc` on Linux. |

`--compiler=gcc`, `--compiler=clang` and `--compiler=msvc` are also accepted. If the chosen compiler is not available, PyCPP stops with a clear message instead of falling back to a different one.

To build the PyCPP compiler itself, use the CMake presets: `linux-gcc-release` (GCC), `windows-gcc-release` (MinGW) or `x64-release` (MSVC). The `macos-release` preset builds with Apple Clang.

### **15.2 Output and diagnostics**

By default PyCPP prints only what matters: the program's own output, warnings, and errors. Errors go to stderr, carry a source location, and make the command exit with status 1.

```console
$ pycpp main.pycpp
80

$ pycpp bad.pycpp
error[E0101]: cannot find 'scor' in this scope
 --> bad.pycpp:3:5
  |
2 |     score: int = 0
3 |     scor += 1
  |     ^^^^
  |
  = help: a similar name exists, did you mean 'score'?

error: could not compile due to 1 error
```

| Option          | Effect                                                                  |
| --------------- | ----------------------------------------------------------------------- |
| `-h`, `--help`  | List the options.                                                        |
| `-v`, `--verbose` | Show the compiler's progress, the exact compile command, and the lexer/parser/analyzer trace. |
| `-o <name>`     | Base name of the output (default: the input file's name without `.pycpp`). |
| `-b`, `--build` | Build an optimised (`-O2` / `/O2`) executable next to the source file instead of running it. |
| `-g`, `--debug` | Build with debug information (see [Debugging](#155-debugging)); `pycpp debug file.pycpp` also opens the debugger. |
| `--compiler <c>` | C++ compiler for the generated code: `gcc`, `clang`, `msvc` or `auto` (see 15.1). |
| `--linker-flags "<flags>"` | Extra flags for the linker, e.g. `--linker-flags "-L./libs"`. Optional: libraries are named in the source with `link "name"` (see [Linking libraries](#linking-libraries)). |
| `--no-auto-link` | Don't link the libraries that well-known headers such as `<raylib.h>` bring with them. |
| `--borrow-check` | Strict ownership rules (see [5.5](#55-strict-borrow-checking---borrow-check)); per file: a `# pycpp: borrow-check` line. |
| `-I <dir>`      | Add a directory to the import search path (repeatable).                  |
| `--single-file` | Compile only the given file; its imports are not compiled with it.       |
| `--no-line-directives` | Leave the `#line` directives out of the generated C++ (C++ errors then point at the `.cpp`, not the `.pycpp`). |
| `--no-pch`      | Don't use the precompiled runtime header (see 15.4).                     |
| `--keep-temp`   | Keep the generated `.h`/`.cpp` files and the executable in `temp/`.     |
| `--no-compile`  | Generate the `.h` and `.cpp` files only.                                |
| `check`, `--check` | Parse and analyse every module, report problems, and stop: `pycpp check main.pycpp`. No C++ is generated or compiled. |
| `--watch`       | Run (or check) again every time one of the program's source files changes. Stop with Ctrl+C. |
| `--error-format <f>` | `human` (default), `short` (`file:line:col: error[E0101]: message`, one per line) or `json` (one object per line). |
| `--explain <code>` | Describe a diagnostic code: `pycpp --explain E0101`.                 |
| `-j <n>`, `--jobs <n>` | Compile up to n modules at once (default: one per CPU core).     |
| `--no-cache`    | Recompile every module instead of reusing unchanged ones.               |

Syntax errors and type errors stop the build. The parser never skips a statement it cannot understand.

Environment variables:

| Variable | Effect |
| --- | --- |
| `NO_COLOR=1` | Plain (uncoloured) diagnostics. |
| `PYCPP_CACHE_DIR` | Where the precompiled runtime header is kept (default: `%LOCALAPPDATA%\pycpp`, `~/Library/Caches/pycpp`, or `$XDG_CACHE_HOME/pycpp` / `~/.cache/pycpp`). |
| `PYCPP_NO_PCH=1` | Same as `--no-pch`. |
| `PYCPP_VCVARS` | Path of `vcvars64.bat`, when Visual Studio is installed somewhere PyCPP does not look. |
| `PYCPP_DEBUGGER` | The debugger `pycpp debug` starts (default: gdb, lldb or Visual Studio, by compiler). |

### **15.3 Incremental and parallel builds**

Each module is compiled to its own object file, and object files are kept in `temp/.cache/` next to the entry file. A module is recompiled only when its generated C++, a generated header it includes, or the compile command (compiler, `--build`) changed, so editing one function body of a large program recompiles one module. Changing what a module exports (a class, a function signature) also recompiles the modules that import it. Modules that do need compiling are compiled in parallel (`-j`). With MSVC, all of them are passed to one `cl /MP` call, so the Visual Studio environment is set up only once.

`temp/.cache/` is safe to delete at any time; `--no-cache` ignores it.

### **15.4 Precompiled runtime header**

Generated code includes `pycpp_runtime.h`, which gives PyCPP programs Python's semantics (printing, exceptions, slicing, string methods, ...) and pulls in a large part of the C++ standard library. Parsing it used to be about 95% of the time g++ spent on a module.

With GCC and Clang, PyCPP now precompiles that header once, the first time it is needed, and reuses it for every program and project. It is kept in the user cache directory (see `PYCPP_CACHE_DIR` above), one copy per compiler version and optimisation level (`--build` uses `-O2`, so it has its own). Building one takes a few seconds; after that, a typical run is around two to three times faster:

| Measured on Linux, g++ 13 | Before | After |
| --- | --- | --- |
| Compile and run a one-file program | ~1.0 s | ~0.4 s |
| The whole regression suite (115 cases) | 55 s | 20 s |

The cache looks after itself: only the eight most recently used precompiled headers are kept (each is 50-100 MB); a precompiled header that the compiler rejects (for example after a compiler update) is deleted and the build is retried without it, so a stale cache can slow one build down but never break it. Delete the directory to reclaim the space, or use `--no-pch` / `PYCPP_NO_PCH=1` to build without it. MSVC builds don't use a precompiled header.

### **15.5 Debugging**

```text
pycpp debug game.pycpp          build with debug information, then open it in a debugger
pycpp game.pycpp -g             run a debug build (or -b -g for an optimised one with debug information)
```

The generated C++ carries `#line` directives, so the debugger works on your `.pycpp` file: breakpoints are set on its lines, the current line is shown from it, and variables keep their PyCPP names.

```text
(gdb) break game.pycpp:12        # lldb: b game.pycpp:12
(gdb) run
(gdb) next / step / finish       # step goes into functions, methods and operators (v + w -> def __add__)
(gdb) print hp                   # also print pos (a struct shows its fields)
(gdb) bt                         # the call stack, with .pycpp lines
```

`pycpp debug` uses gdb with g++, lldb with clang++ (either one if the other is missing), and Visual Studio (`devenv /debugexe`) with MSVC. Set `PYCPP_DEBUGGER` to use another, for example `PYCPP_DEBUGGER="gdb -tui"`.

### **15.6 Editor integration**

`pycpp check file.pycpp --error-format=short` prints one line per problem in the format most editors understand. `.vscode/tasks.json` contains three tasks built on it: **pycpp: check current file** (the default build task, Ctrl+Shift+B), **pycpp: watch current file** (re-checks on every save), and **pycpp: run current file**. Their problem matcher underlines errors and warnings in the editor and lists them in the Problems panel.

For tools and extensions, `--error-format=json` prints one JSON object per line on stderr:

```json
{"file":"/src/game.pycpp","line":12,"column":9,"end_line":12,"end_column":13,"severity":"error","code":"E0101","name":"unknown-name","label":"","hint":"did you mean 'score'?","notes":[],"message":"cannot find 'scor' in this scope"}
```

`end_column` is exclusive. `"message"` is always the last key.

## Examples and recently demonstrated syntax

The `PyCpp/examples` directory contains runnable examples grouped by topic. The
`run_all.ps1` script runs the console examples and, unless `-NoGui` is supplied,
the Raylib demos. Supporting module files are compiled through their importing
entry points rather than run independently.

### Additional syntax and language features

These are demonstrated in the examples:

- `constexpr NAME: T = value` for compile-time constants.
- Conditional expressions: `value = a if condition else b`.
- Membership: `item in collection` and `item not in collection`, including string
  substring checks.
- Numeric literals: hexadecimal (`0xFF`), binary (`0b101`), and exponent
  notation (`1.5e2`); conversion helpers `bin()`, `oct()`, and `hex()`.
- Arithmetic: true division `/`, floor division `//`, modulo `%`, exponentiation
  `**`, and compound floor-division assignment (`//=`).
- Collection helpers demonstrated by examples include `len`, `range`, `sum`,
  `min`, `max`, `sorted`, `randint`, list `append`, indexing, and dictionary
  `items()` iteration.
- Exception handling: `try`, `except`, optional exception binding, multiple
  exception types, `else`, `finally`, `raise`, bare `raise`, and custom
  exception classes derived from `Exception`.
- Pointer operations: address-of, dereference, pointer arithmetic, pointer
  chains, heap allocation through `mem.alloc[T]`, and release through
  `mem.free`.
- Pointer element iteration: range-for over pointer-valued collections retains
  the pointer element type, allowing member access to generate pointer access
  (`->`) instead of value access (`.`).
- `match` / `case` pattern selection, including multiple literal alternatives
  (`case 2 | 3`) and the wildcard fallback (`case _`).
- `defer` schedules a statement for scope exit, including early returns; the
  low-level example uses it to release a `mem.alloc` allocation.
- `input(prompt)` reads a typed value from standard input (the destination
  variable's declared type determines conversion).
- `use <header>` includes an external C/C++ header. External libraries can be
  linked with `link "name"` lines; `use <raylib.h>` links Raylib by itself.

The language features added more recently (slicing, `del`, chained comparisons,
sequence and set operators, `str.format`, list unpacking, ...) are covered by the
regression tests in `PyCpp/tests/language/`, which double as small examples.

### Example projects

| Folder | What it demonstrates |
| --- | --- |
| `simple` | Basic output, imports, input, arithmetic, built-ins, collections, conditionals, membership tests, literals, and exceptions. |
| `imports` | Packages (`__init__.pycpp`), `import ... as`, dotted and relative imports, two modules with the same file name in different folders, and an import cycle. |
| `oop` | Classes, constructors, methods, and object-oriented code. |
| `nesting` | Nested control flow and imports across modules. |
| `module_regression` | Regression checks for duplicate exported names across imported modules through distinct module-qualified imports. |
| `low_level` | Allocation, references, pointer arithmetic, pointer chains, `defer`, `match`, and assertions. |
| `raylib` | RAII window/frame helpers (`gfx.pycpp`), particles, Snake (enums + structs), Dodge and Space Defender (enum game states, `match`, RAII), plus the old linked-list Snake. |
| `apps` | Larger console programs: an inventory, text statistics and a vending state machine. |
| `errors` | One file per kind of compile error, to see what PyCPP's diagnostics look like. |

### Running the examples

From the repository root in PowerShell:

```powershell
.\run_all.ps1
# Skip Raylib graphical examples:
.\run_all.ps1 -NoGui
# Save verbose compiler output for each run:
.\run_all.ps1 -Verbose
```

Raylib examples require Raylib to be installed; `use <raylib.h>` links it, so no linker flags are needed. `run_all.ps1` is for Windows PowerShell and uses `--compiler gcc`; on any platform, run a single example with `pycpp main.pycpp` from its folder.

# **16. Design Philosophy**

PyCPP follows five core principles:

1. **Readable:** Code should look and feel like Python.
2. **Powerful:** Developers should have access to C++ capabilities.
3. **Predictable:** Static typing and explicit semantics should make behavior understandable.
4. **Native:** Generated code should compile directly to native machine code.
5. **Flexible:** Beginners should be able to write simple code, while advanced developers retain low-level control.

# **The PyCPP Vision**

# **PyCPP**

## Pythonic Syntax. Native C++ Power.

Write less boilerplate. Keep complete control. Get native performance.

**The simplicity of Python. The power of C++.**

*Note: PyCPP is an AI-designed language project.*

## Diagnostics and tests

PyCPP reports problems in a compact, Rust-like format: an error code frame with the source line, a caret under the
offending token, a label, notes and a `help:` line. One run reports as many independent errors as it can, followed by a
summary (`could not compile due to 2 errors; 1 warning emitted`). Set `NO_COLOR=1` to disable colours.

Compile-time checks include: unknown names and types (with "did you mean"), slice indices that are not integers, wrong argument counts and types in calls to
your own functions, methods and constructors, unknown methods, statements outside functions, a missing `main`, unused
variables, unreachable code, functions that can end without returning, floats or true divisions stored in integers, and
the lifetime checks of section 5.4 (use after move or free, double free, dangling pointers, collections changed while
iterated, leaks).
The generated C++ carries `#line` directives, so if the C++ compiler still rejects something, the error is shown against
the PyCPP line that produced it.

The carets underline the whole construct a diagnostic is about: all of `total / count`, not just its last token; an
unterminated string is underlined to the end of the line. Errors and warnings are printed together, sorted by file, line
and column.

**Diagnostic codes.** Every error and warning has a stable code (`error[E0101]`, `warning[W0001]`), so each one can be
documented, searched for and tested precisely. `pycpp --explain E0101` describes a code; the full list is in
[`PyCpp/docs/error-codes.md`](PyCpp/docs/error-codes.md). Codes `E00xx` are syntax errors, `E01xx` name and type
errors, `E02xx` module and build errors, `E03xx` command-line errors, and `Wxxxx` warnings. `E0009` (chained
comparisons) is no longer reported, since chained comparisons are now supported.

**Silencing a warning.** A `# allow:` comment silences warnings on its line, by name or code; on a comment line of its
own it applies to the next line. Errors cannot be silenced.

```python
scratch: int = compute()       # allow: unused
# allow: division
pixels: int = width / 2
legacy: int = 1                # allow: W0001, W0008
```

Warning names: `unused` (W0001), `unreachable` (W0002), `missing-return` (W0003), `float-to-int` (W0004),
`mismatched-operands` (W0005), `no-member` (W0006), `unknown-exception` (W0007), `division` (W0008), `index-type`
(W0009); `all` silences every warning on the line.

`list[i]` is bounds-checked: negative indices count from the end and an out-of-range index raises `IndexError`.

Regression tests live in `PyCpp/tests/` (`errors`, `warnings`, `crashes`, `regressions`, `diagnostics`, `language`,
`types`, `tooling`, `modules`). Each case declares what it expects in leading comments (`# expect-exit: 1`,
`# expect-stderr: error[E0101]`, `# expect-stderr-sequence: ...` for output that must appear in order, `# runs: 2` to
run a case twice). Run them with:

```bash
python PyCpp/tests/run_tests.py                  # everything
python PyCpp/tests/run_tests.py errors crashes   # some folders
python PyCpp/tests/run_tests.py -k unused -v     # filter by name, show output
python PyCpp/tests/run_tests.py --compiler clang # build the cases with clang++ (default: gcc)
python PyCpp/tests/run_tests.py --list           # list the cases
```

The runner finds `pycpp` on `PATH`, in the CMake output folders (`out/build/*/out/`), or through `--pycpp <path>` /
the `PYCPP` environment variable. CI runs the suite on Linux (gcc), macOS (clang) and Windows (MSVC).
