let update the driver to use the new argparse API for command line parsing. The new API uses a more modern and flexible approach to define command line options and arguments.

update Argparse.h in driver derectory to use the Command + Registry + Composite + Front Controller Architecture.

let it achieve the following goals:

1. **Modularity**: Each command should be encapsulated in its own class, making it easier to manage and extend the command line interface.
2. **Extensibility**: New commands can be added without modifying existing code, adhering to the Open/Closed Principle.
3. **Separation of Concerns**: The command line parsing logic should be separated from the command execution logic, allowing for cleaner and more maintainable code.
4. **Reusability**: Common functionality can be abstracted into base classes or utility functions, promoting code reuse across different commands.
5. **Consistency**: The command line interface should have a consistent structure and behavior, making it easier for users to understand and use.

main commands to for
`cora src/main.cora -o main`

run subcommand (Commands/Run.h)
`cora run`
`cora run --bin cli`
`cora run -p <package-name> --bin cli`
`cora run --bin cli -- --some-flag value`
fmt subcommand (Commands/Fmt.h)
`cora fmt`
`cora fmt --check`
`cora fmt src/main.cora`
`cora fmt --exclude src .`

dont introduce/create any new file.
dont add check and build command the driver itself is the builder
`cora src/main.cora -o main`
`cora src/main.cora --emit-cir --emit--air`
and vet is the static analyzer
`cora vet src/main.cora --check`
update driver class.
