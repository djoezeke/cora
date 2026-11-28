# Keywords

Cora divides keywords into two categories

## Strict

These keywords can only be used in their correct contexts.
They cannot be used as the names of:

- Items
- Variables and function parameters
- Fields and variants
- Type parameters
- Lifetime parameters or loop labels
- Macros or attributes
- Macro placeholders
- Crates

The following is are list of strict keywords :

- async : Return a Future instead of blocking the current thread.
- await : Suspend execution until the result of a Future is ready.
- break : Exit a loop immediately.
- const : Define constant items or constant raw pointers.
- continue : Continue to the next loop iteration.
- dyn: Dynamic dispatch to a trait object.
- else : Fallback for if and if let control flow constructs.
- enum : Define an enumeration.
- extern : Link an external function or variable.
- false: Boolean false literal.
- func : Define a function or the function pointer type.
- if : Branch based on the result of a conditional expression.
- in: Part of for loop syntax.
- let : Bind a variable.
- match : Match a value to patterns.
- mod: Define a module.
- mut : Denote mutability in references, raw pointers, or pattern bindings.
- pub : Denote public visibility in struct fields, impl blocks, or modules.
- return : Return from function.
- static: Global variable or lifetime lasting the entire program execution.
- struct : Define a structure.
- true : Boolean true literal.
- union : Define a union; is a keyword only when used in a union declaration.
- unsafe : Denote unsafe code, functions, traits, or implementations.
- using : Define a type alias, associated type or bring symbols into scope.
- while : Loop conditionally based on the result of an expression.

let
mut
const
func
struct
union
enum
async
await
yield
return
comptime
macro
mod
pub
if
else
match
for
while
unsafe
defer
goto
break
continue
import
void
inline
static
extern
null
using

## Reserved

These keywords aren’t used yet, but they are reserved for future use. They have the
same restrictions as strict keywords. The reasoning behind this is to make current
programs forward compatible with future versions of Cora by forbidding them to use
these keywords.

in
do
final
try
static
safe
