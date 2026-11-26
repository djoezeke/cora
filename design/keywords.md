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
