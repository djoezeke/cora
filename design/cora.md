## Packages and Modules

```
backyard
├── cora.toml
├── cora.lock
├── build.cora
├── src
│   ├── garden
│   │   ├── lib.cora
│   │   ├── veg.cora
│   │   └── veg_test.cora
│   └── main.cora
├── test
│   └── garden.cora
├── testdata
│   └── fuzz
├── benches
│   └── startup.cora
├── .cora-cache/
└── .cora-build/
```

```cora
// src/garden/lib.cora

import "veg";
```

```cora
// src/garden/veg.cora

pub struct Asparagus {}
```

```cora
// src/main.cora

import "garden::veg::Asparagus";

fn main() {
  let plant = Asparagus {};
  println("I'm growing {plant:?}!");
}
```

## Workspace

```
├── cora.toml
├── cora.lock
├── build.cora
├── packages
│   ├── add_one
│   │   ├── cora.toml
│   │   ├── build.cora
│   │   └── src
│   │       └── lib.cora
│   └── adder
│       ├── cora.toml
│       ├── build.cora
│       └── src
│           └── main.cora
├── .cora-cache
└── .cora-build
```

## Build, test, benchmark, and packages

The manifest is the declarative source of truth. `build.cora` is optional and
only needed for generated sources, custom tools, or packaging:

```sh
cora build
cora pkg build
cora run
cora test --filter garden
cora test --list
cora test --bench --filter parse
cora test --fuzz parse_url --fuzztime 30s
cora bench --save-baseline benches/baseline.json
cora pkg init backyard --bin
cora pkg add garden-core --features std
cora pkg vendor
```

- `cora test` and `cora bench` use the same compiler, target model, and cache as
  `cora build`; they are not separate toolchains.
- `cora pkg build` is an alias for `cora build`; both invoke the same build
  orchestrator.
- `cora pkg add`, `remove`, `update`, `fetch`, and `vendor` manage dependencies
  and `cora.lock`; they do not compile code.
- `.cora-cache` holds the content-addressed cache for every stage.
- `.cora-build` holds executables, libraries, objects, manifests, and reports.

See [`structure.md`](structure.md) for the complete repository and project
layout, [`toolchain.md`](toolchain.md) for command behavior, and
[`packages.md`](packages.md) for package resolution and build orchestration.

## Macros

The functionality and syntax of Cora can be extended with custom definitions called
macros.
There are two ways to define new macros:

- Declarative macros (macro) :
  Declarative macros operates on raw token stream.

```cora
macro vec {
    // Match a comma-seperated list of expression
    ($( $t:expr),* $(,)? ) => {
        {
            let mut temp = Vec::new();
        	$(temp.push($x);)*
        	return temp;
        }
    };
}
```

- Procedural macros (macro func) :
  Procedural macros operates on typed abstrac syntax tree (AST).

```cora

```

### Macros invocations

Macros invocations can be resolved via two kinds of scopes:

- Textual Scope
- Path-based Scope

### Metavariables

In the matcher, $ name : fragment-specifier matches a Rust syntax fragment of the
kind specified and binds it to the metavariable $ name.

Valid fragment specifiers are:

- block : a BlockExpressionNoInnerAttributes
- expr : an Expression
- ident : an IDENTIFIER*OR_KEYWORD except * , RAW_IDENTIFIER, or $crate
- item : an Item
- lit : matches - ?LiteralExpression
- meta : an Attr, the contents of an attribute
- pat : a Pattern (see macro.decl.meta.edition2021)
- pat_param : a PatternNoTopAlt
- path : a TypePath
- stmt : a Statement without the trailing semicolon
- ttree : a TokenTree (a single token or tokens in matching delimiters () , [] , or {} )
- type : a Type
- vis : a possibly empty Visibility qualifier

## Functions

qualifiers:

- unsafe
- const :

```cora
unsafe extern "C" const func f() {}
```

- async :

```cora
unsafe extern "C" async func f() {}
```

- extern : The extern function qualifier allows providing function definitions that can be called
  with a particular ABI:

```cora
extern "ABI" func foo() { /* ... */ }

func foo() { /* ... */ }
// is equivalent to :
extern "cora" func foo() { /* ... */ }
```

### Variadic Function

```cora
unsafe func print(fmt: []u8, ap: ...) -> f64
{
}
```

### Attributes on Functions

### Generic Data Types

We use generics to create definitions for items like function signatures or structs, which we
can then use with many different concrete data types. Let’s first look at how to define
functions, structs, enums, and methods using generics. Then, we’ll discuss how generics
affect code performance.

### Function Definitions

fn largest<T>(list: &[T]) -> &T {
let mut largest = &list[0];
for item in list {
if item > largest {
largest = item;
}
}
largest
}

fn main() {
let number_list = vec![34, 50, 25, 100, 65];
let result = largest(&number_list);
println!("The largest number is {result}");
let char_list = vec!['y', 'm', 'a', 'q'];
let result = largest(&char_list);
println!("The largest char is {result}");
}

## Closures

Cora’s closures are anonymous functions you can save in a variable or pass as arguments to
other functions. You can create the closure in one place and then call the closure elsewhere
to evaluate it in a different context. Unlike functions, closures can capture values from the
scope in which they’re defined.
