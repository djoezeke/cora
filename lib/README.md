# Cora libraries

The libraries are written in Cora and lower through the same compiler pipeline
as user modules. `corelib/` contains platform-independent helpers and has no
runtime or operating-system dependency. `std/` is the hosted layer; it uses
the hosted C ABI for console and file services. A backend must preserve the
declared external C symbols or provide equivalent hosted bindings.

Import library modules by path, for example:

```cora
import "corelib/core";
import "std/io";
import "std/file";
```

`corelib/core.cora` currently provides `min_u32`, `max_u32`, and `is_ok`.
`std/io.cora` provides `println`, `read_console_byte`, `write_console_byte`,
and `io_succeeded`. `std/file.cora` provides byte-oriented `open_read`,
`open_write`, `close`, `read_byte`, `write_byte`, and `file_succeeded`.
`read_console_byte` and `read_byte` return the hosted C `EOF` value on end of
input or error; nonnegative values are bytes.

The project driver searches the project source tree first, then `lib/`
directories in the project root and its parent directories. This lets
repository examples use the checked-in library without copying it into each
project.
