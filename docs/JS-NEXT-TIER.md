# The next JavaScript tier: a design

Nothing here is built. It says what a general compiler for page code would look like in this engine, what stands in
its way, and what to measure before starting. The present tier (docs/JS-JIT.md) compiles integer loops and array
callbacks only, so ordinary page code runs in the interpreter.

## Why

On ordinary code (`bench/js/tiergap`) the interpreter takes about twice the time of Chrome's interpreter, and tens
of times that of Chrome's compilers. The first factor can be had by a better interpreter. The second can't.

## How others do it

- V8 runs bytecode, then Sparkplug: one pass over the bytecode, no optimizing, the same frame as the interpreter.
  Above it Maglev and TurboFan use the types seen so far and go back to the interpreter when they were wrong.
- JavaScriptCore and SpiderMonkey also begin with a baseline compiler whose gain comes from inline caches and from
  not decoding instructions. SpiderMonkey shares those caches between its interpreter and its compilers.
- Hermes compiles ahead of time to compact bytecode, and puts start-up and memory before peak speed.

What they have in common: the first compiler is simple, keeps the interpreter's frames, and can stop at any
instruction. That is the part worth doing here.

## What the engine already offers

- Bytecode works on registers, and all registers are in `Runtime.stack`. Native code that reads and writes them
  there can stop before any instruction, and the interpreter goes on from that `pc` with nothing to convert.
- A value is 64 bits with the tag on top. Objects are indexes into `Runtime.heap`, and the collector never moves
  them. So compiled code needs no stack maps and no patching after a collection.
- Property sites hold shapes and offsets. They can be compiled in as constants.

## The tier

One pass over a function's bytecode, when its calls and loop turns reach a limit. For each instruction one of:

1. *Inline*: moves, constants, jumps, int32 and double arithmetic, comparisons, dense array reads and writes, own
   and watched prototype properties (up to four shapes), scopes, calls of and returns from compiled functions.
2. *Leave*: write back `pc` and return. The interpreter does this instruction and comes back at the next one.

Three things are in registers for good: the addresses of the stack window and of the heap, and the fuel. Fuel is
counted as the interpreter counts it, so deadlines and collections come at the same places. Nothing is allocated in
native code at first.

Safety: every heap index is compared with the heap's length, as the interpreter does. Generated code can then read
and write the heap's array and the stack's array, and nothing else, whatever a script does. Pages are written
once and never writable and executable together, as now.

Memory: about 10 to 20 bytes of code for each bytecode word is the usual size. Only hot functions are compiled,
with a limit of 2 MB for a page, and all of it goes when the page does.

## What stands in its way

**The language.** Blood lets a function call native code only if it `needs` the service, and a stored
`fn(...)` value can't. Built-ins are stored `fn` values and call scripts (`map`, `sort`, event listeners), so the
interpreter's loop can't be given the service. This is why the present tier sits behind a mailbox on another
thread. Three ways out:

| Way | Cost |
|---|---|
| Lend the heap and the stack to the worker for each run. Both are `Vec`s, so lending is moving two pointers | A handoff between threads for each entry and exit. Good for long loops, bad for short calls |
| Keep hot loops over built-ins inside the loop, so that no stored `fn` lies between, and pass `needs` from the host down | A large change of signatures through the engine |
| A newer Blood in which a stored function can carry a shareable service | Not in 0.0.21 |

**The sandbox.** The page process forbids new executable memory. Any compiler needs the exception described in
docs/JS-JIT.md. That has to be worth its price.

## Before building

1. Measure a round trip to the worker on Windows, sleeping and awake. If a handoff costs more than about 300
   interpreted instructions, lending helps only loops that stay inside for long.
2. Count, on real pages, how much time is spent in functions called more than 1,000 times. Most pages run most of
   their code once. If the share is small, parsing, memory and the interpreter matter more.
3. Count how often such code would leave: calls of built-ins, allocation, strings.

Build it if these say that real pages, not only benchmarks, get at least a quarter off their script time.

## Order

1. Arithmetic, jumps, arrays and own properties, for loops, with the heap lent.
2. Calls between compiled functions.
3. Prototype properties, scopes, allocation from the bump range.

After each step, Test262 must give the same results with the tier on, off and forced from the first call.
