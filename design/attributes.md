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
- test
- bench
- fuzz
- Lint check attributes
- Procedural macro attributes

### Test attributes

Naming conventions discover test-like functions without attributes. The
following attributes are optional overrides for metadata that a name cannot
express:

```cora
[[test]]
[[test(tags = ["db", "slow"], timeout_ms = 5_000)]]
[[test(ignore)]]
[[test(should_panic)]]
[[bench(tags = ["memory"])]]
[[fuzz(tags = ["parser"])]]
```

`[[test]]`, `[[bench]]`, and `[[fuzz]]` select the entry kind when the function name
does not use the conventional prefix. `tags` accepts a list of lowercase tag
names. `ignore`, `should_panic`, `serial`, `timeout_ms`, and `hermetic` are
per-entry options. A file-level `#![test(tags = [...])]` applies tags to every
entry in the file. Invalid options or tags are diagnostics, not silently ignored
metadata. See [`testing.md`](testing.md) for the discovery and ABI contract.

Example :

```cora
[[attribute]] func foo_oof(arg: u8) -> void {
}

// parameter attributes
func foo_oof([[attribute]] arg: u8) -> void {
}
```
