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
