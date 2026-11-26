# Attributes

## Field/Variable Attributes

- align

## Enum Attributes

The attributes that have meaning on a enums are:

## Struct Attributes

The attributes that have meaning on a structs are:

- packed
- align

## Union Attributes

The attributes that have meaning on a unions are:

## Function Attributes

The attributes that have meaning on a function are:

- cold
- pure
- deprecated
- doc
- export_name
- inline
- link_section
- must_use
- no_mangle
- Lint check attributes
- Procedural macro attributes

Example :

```cora
[[attribute]] func foo_oof(arg: u8) -> void {
}

// parameter attributes
func foo_oof([[attribute]] arg: u8) -> void {
}
```
