# The next JavaScript tier: a design

Nothing here is built. It says what a general compiler for page code would look like in this engine, what stands in
its way, and what to measure before starting. The present tier (docs/JS-JIT.md) compiles integer loops and array
callbacks only, so ordinary page code runs in the interpreter.

## Why

On ordinary code (`bench/js/tiergap`) the interpreter takes about twice the time of Chrome's interpreter, and tens
of times that of Chrome's compilers. The first factor can be had by a better interpreter. The second can't.

## What Speedometer spends its time on

One pass of Speedometer 3.1 in an engine of 1 January 2027 without LTO, 17,344 samples, each given to the operation the
interpreter was in. Shares of all samples, so waiting counts as well. JavaScript is about half of them; 20% is in Windows
(12% waiting for input), 7% in DOM code, 7% in styles, 4% in drawing, 2% in layout.

| Operation | In the loop | In its helpers | What a compiler saves |
|---|---|---|---|
| Calls and returns | 4.9 | about 4, without collections | Most of it: frames and arguments set up for a known function |
| Reading and writing properties | 4.1 | 3.0 | The loop's part. Helpers only where the shape is known |
| Fetching and decoding | 6.0 | | All of it, with whatever is compiled |
| Comparing and arithmetic | 1.5 | 1.9 | Small numbers. 0.7 is comparing strings |
| Variables of outer functions | 2.1 | 0.3 | Most |
| Moves and constants | 1.9 | | All |
| Jumps | 1.4 | | Most |
| Array elements | 1.1 | 0.7 | Dense arrays |
| Collections | | about 4 | Nothing |

Joining strings hardly shows (0.1). Strings matter where names are looked up and compared.

**What to expect.** The loop is 25% of all time. A tier that made it free would make Speedometer a third faster, not eight
times. One that also halves the helpers gets to about 1.5 times. The rest of the distance to Chrome is in DOM code,
styles, drawing, collections and waiting, and waiting is the largest single part: see first why 12% is spent there.

**The handoff** (`tests/jsjit/handoff.c`, on a PC that was busy): 0.1 microseconds to a thread that spins, 28 to 45 to one
that sleeps, and up to 240 in the worst tenth. So code on a second thread suits long loops. Speedometer makes many short
runs of calls, where a spinning thread would take a second core. This tier has to run on the page's own thread, so the
second way out below, or the third, comes before any code.

## Order of work for it, by gain

1. Let the interpreter's loop call native code on its own thread (`needs` through the signatures, or a newer Blood). Try it
   with one kernel. Nothing else here pays without it.
2. Moves, constants, jumps, small-number arithmetic and comparing, and own properties with a known shape: about 15 of the
   25%, since decoding goes along with them.
3. Calls between compiled functions, and returns: about 7 more.
4. Variables of outer functions, prototype properties, dense arrays: about 4.
5. The maker takes larger requests: bytecode of a whole function, checked there again, several pages of code for each, and
   numbers of a script hidden. Heap indexes are checked in the code that it makes, never by the page's word.

Without a compiler, two things can start now: the waiting (12%), and calls, whose frames are the largest helper cost.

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

**The sandbox.** The page process forbids new executable memory. `--native-js` gets code from another process without an
exception for the page: see docs/JS-JIT.md, "Under the lock".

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
