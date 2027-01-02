# Automatic JavaScript tiers

Cold code starts in the interpreter. On eligible hosts hot arithmetic loops
and array callbacks can automatically run generated machine code. No new
compiler, runtime download, daemon, setup or page-side switch. For example:

```sh
blood-browser eval --timings --html '<p>local</p>' \
  --script '(()=>{let s=0;for(let i=0;i<10000;i++){s+=(i^31)}return s})()'
```

The example returns 49995256. On a supporting host look for a nonzero
`js native iterations #n` in the timings. CLI and HTTP JSON timings also
distinguish pages, exits, refusals, local folds and fused predicates.
`js compile batches` is the first round trip of each new kernel, summed
in microseconds, not just compilation. No extra output on ordinary runs.

* Supported: Linux and Windows x86-64, 4 KiB pages, executable publication allowed.
  Single and multi-URL CLI jobs and both HTTP service pools use one
  assignment per job. Playwright, CDP and WebDriver use page assignments.
  A warm service may retain a network task but **not** native code between
  jobs. The launcher never starts a compiler worker before forking.
* The host checks task width and probes a private W→RX transition on an
  empty page before attaching a worker. No code runs in the probe. Require
  at least four task slots for CDP (reader, writer and network crew), three
  for render jobs with an I/O task, two in standalone JS drivers. Each
  page process has its own pool. Channel waits yield the task slot, including
  during WebGL work. On supported pages one scoped mailbox task may wait
  for work; there is no process-wide JIT thread. Only hot eligible requests
  cause compilation. Script-disabled render jobs and environment-isolated
  tool workers stay on the interpreter.
* Other platforms, narrow pools, builds with `BB_NO_JIT` and ordinary
  mapping/protection failures fall back. The browser does not relax OS
  policy or add page permissions. As with other syscalls, a policy that
  **kills** the process instead of returning an error cannot be recovered
  from: disable the tier before launch in that environment. Native code
  generation does not make untrusted content safe.
* Local override only: set `BLOOD_JS_JIT=0` for interpreter-only mode;
  `trace` prints worker counters to stderr; legacy `1` is the same as
  automatic, not a way to force an unsupported host. Unrecognized nonempty
  values turn it off. No page, HTTP request or CDP command can enable it.

With Playwright and a CDP session attached to a page:

```js
const cdp = await page.context().newCDPSession(page);
console.log(await cdp.send('Blood.getJitStats'));
```

These are page-assignment counters. `enabled` means a worker was
attached, not that any code ran. `pages` counts kernels addressable by the current
document generation. The other counters are cumulative: `published` counts
all successful publications, `batches` requests reaching generated code, `exits` rejected batches,
`iterations` iterations in successful native batches, `refused` compilation
or capacity refusals. `compileBatchNsTotal` is the sum of
the first round trip of **each** published kernel, including handoff
and execution, not just compilation. These counters stay with the
assignment across document swaps and checkpoint restoration. CLI trace reports worker counters including
`build_ns` (compilation and publication). CDP also counts `folded` turns in
local reductions / dense transforms and `fused` short string predicates.
With job timings on, `js elided arrays #n` counts private arrays replaced
by a scalar total. These are not reported as native execution. A fast program may have no native
hits. Changing the mode does not disable pre-existing bytecode specializations
or general improvements to built-ins.

## Execution and exits

* The normal compiler recognizes bounded straight-line register expressions
  at counted backedges. The first 64 backedges still interpret. Unsupported
  code, initial callback invocations, coercions, uncommon numeric cases,
  proxies, holes, accessors and failed guards take the original instructions.
  Pure map, filter and reduce callbacks can run as a batch, never one native
  worker request per element. A separate local path for short string
  predicates checks the actual methods and live property sites. A
  projection or filter whose sole consumer is a validated dense sum
  returning the total can omit its private output. This requires the
  original methods and default species, numeric inputs, a pure callback,
  a strict frame and no observable use of the array.
* A guarded `forEach` update may only write one initialized captured
  numeric binding. Completed prefixes are visible at the original tick
  boundaries. Values iterators must have the original next method;
  indexed writes require existing writable entries. These local chunks
  leave the normal poll, deoptimization and iterator-close paths intact.
* A scoped worker owns the native service. Like the WebGL pool, it receives
  jobs through a bounded channel. Only a fixed-size private numeric packet
  and a small list of arithmetic operations go across. The engine has no OS
  capabilities. No native address enters JS state, no call into JS from
  generated code, no heap pointer or property cache in native code.
  Inputs, including captured values, are read again for every batch.
* The backend in `pkg/jsjit/kernel.c` validates the whole arithmetic
  program (at most 20 operations, or 56 for integer flows), emits only fixed instruction forms and
  resolves bounded internal jumps. No JS bytes are executed. Code is written
  once into a private non-executable mapping and published read/execute only,
  never RWX. A failed allocation/protection change leaves the interpreter
  available. At most 64 pages (256 KiB) per assignment; no eviction of live
  code. Identical instruction words and mode in one live runtime and realm
  can reuse a compiled page. Captures, array data and property slots are
  never cached in those pages. Replacing the document or switching history
  or checkpoint hosts invalidates all tickets, including those of parked
  heaps. The worker releases the old arena before the first new publication,
  or on shutdown if the new document stays cold. A single generation can
  still fill all 64 slots; additional kernels then interpret. A restored
  page can recompile. No executable mapping crosses assignments.
* Native work is speculative. The worker checks the absolute deadline between
  tiles of at most 256 iterations, with at most 4,096 iterations per request.
  The interpreter accounts for the original backedges, calls, polls and
  safepoints before commit. Neither a failed numeric guard nor an interrupted
  packet can publish partial writes. The stack and environment stay rooted;
  the new tiers stay out of GC stress execution. After promotion, exact
  integer/fixed-point sums can reduce a range or dense list locally, avoiding
  a round trip. Simple exact sums below 2,048 elements prefer that path
  even on the first hot visit. Non-exact arithmetic isn't reassociated. Fixed, unshared
  integer typed-array reads recheck detachment and bounds.
* In a hot loop calling a unary numeric function, the compiler can also
  move invariant work out of repeated calls. It validates the complete
  initializer, an exact additive reduction with a parameter-independent
  trip count, and the return. For that restricted expression tree it
  derives a constant and a linear coefficient. They are used only within
  one synchronous request. The worker runs the **outer** loop, while
  `folded` includes the eliminated inner turns. There is no result cache
  between calls or across mutations. Workloads which store every return
  or run arbitrary callbacks do not benefit from this outer optimization.
  A batch cost divided by its count isn't the latency of an isolated call.

## On Windows

The desktop page host (`pkg/pagehost/kernels.blood`) has the tier off, because its sandbox forbids new executable
memory. `pagehost --kernels serve` turns it on. The generated code is the same as on Linux:

* It uses the System V calling convention. Only `bb_kernel_run` calls it, through a pointer of that type, so the
  C compiler saves what Windows expects to survive (`rsi`, `rdi`, `xmm6` to `xmm15`).
* A page is allocated read/write with `VirtualAlloc`, filled, then changed once to execute/read. It is never
  writable and executable, and never writable again.
* Kernels for nested loops move the stack pointer, so their page ends with unwind information, registered with
  `RtlAddFunctionTable` and removed before the page is freed. The others are leaf functions, which Windows
  unwinds without any.

What a locked process must allow: one thread changing a private 4 KiB page from read/write to execute/read, at
most 64 pages at a time. Under the dynamic code policy (ACG) that takes `ProhibitDynamicCode` **with**
`AllowThreadOptOut`: in the creation flags,
`PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON_ALLOW_OPT_OUT` (3 << 36, not 1 << 36). The
thread that publishes a page opts out for that one call and back in after it. Nothing else is needed: no
writable and executable memory, no other process, no handle, no file, no change to the control flow, signing or
shadow stack policies. Under the strict policy `bb_kernel_permitted` says no before a worker starts, and
everything is interpreted. That is the page host's policy today. `tests/jsjit/check.sh` tries all three cases.

Opting out is a weaker lock: code that already controls a page process could opt out as well. Keeping the
strict policy is a fair choice where that matters more than loop speed.

## Guarded integer flows and text

* Longer integer reductions can lower bounded forward conditions, a
  conditional skip, nonnegative remainder by a positive literal and
  immediately narrowed positive division. A failed arithmetic guard,
  even on an eagerly computed selection arm, discards the whole private
  packet. No indirect jumps, generated calls or JS heap access. The only
  extra jump skips to a fixed end-of-element path.
* A strict synchronous chain of dense maps and at most one filter
  can execute as one integer transform when the intermediate arrays are
  private. Verify live receiver, native methods, callback code, captured
  cells, constructor and species. Keep the final array unless an entire
  scalar reduction through return proves that it too cannot escape.
  Body effects, unsupported fields, side exits and observable species
  fall back to ordinary execution. Account for the original callback
  ticks, native polls and loop latches even without those allocations.
* Once promoted, small flows (at most 512 lanes) with a proven
  explicitly narrowed affine recurrence can instead evaluate independent
  operators in 48-element columns in the existing packet. These are
  **local folds**, not native iterations. Materialized chains up to
  320 lanes can also use those columns, staging the outputs beyond
  the columns until the last guard succeeds. As before all live inputs
  are reread at each entry. Preserving store or call order is mandatory.
* Flat text prefix tests can compare a short pattern a word at a time.
  Case folding still validates the complete ASCII receiver. Guarded
  string accumulations use at most the current fuel window; the local
  counter includes these elements. A private split can produce just the
  requested field, but an out-of-range lookup still uses a real array.
  CLI timings also report elided splits and appended strings. The dense
  JSON writer uses one shape only within the call and returns to generic
  serialization on any unsupported record.

* Nested integer pipelines (mode 6) lower an outer counted loop calling
  a guarded inner flow (`pipeline.fused`, `pipeline.chain`, `array.xor`,
  `array.filter`) into one x86-64 kernel. When CPUID + XGETBV report
  AVX2 support and 64-bit interval range analysis proves all inner
  operations overflow-free over `[-2^20, 2^20]`, the kernel executes an
  8-wide AVX2 loop with automatic runtime fallback to scalar x86-64 for
  out-of-range inputs and scalar tails.

A small emitter instead of a general compiler such as Cranelift keeps the
build within the existing toolchain and the input language narrow. The
trade-offs are a single backend, little control flow, a worker and snapshot
cost, and little benefit to cold or highly dynamic code.

## Check a release build

```sh
tests/jsjit/check.sh
node tests/jsjit/execution.mjs "$BROWSER" --require-native
node tests/jsjit/affine.mjs "$BROWSER" --require-native
node tests/jsjit/arrays.mjs "$BROWSER" --require-native
node tests/jsjit/flow.mjs "$BROWSER" --require-native
python3 -B tests/jsjit/assignments.py "$BROWSER" --require-native
npm ci --prefix tests/cdp
node tests/jsjit/checkpoint.mjs "$BROWSER"
node tests/jsjit/history.mjs "$BROWSER"
node tests/jsjit/pages.mjs "$BROWSER" --require-native
taskset -c 0-3 node bench/js/jit.mjs "$BEFORE" "$BROWSER" "$FULL_CHROME" 8
```

The existing CLI, assignment and kernel checks also run in Linux integration CI. Use
`--expect-fallback` instead of `--require-native` on unsupported Linux
hosts, and omit the native checkpoint test there. The benchmark requires
a supported host and runs with the setting absent for the automatic arm. The benchmark checks the result
of each measured batch, including pilots, and prints JSON lines. Compare
per-input medians within a run. First-use wall clocks can quantize to zero.
`tests/test262/run.py` and `bench/js`'s native driver accept the same
environment switch; keep compiler builds and timings separate.

## Under the lock

Off unless the program gets `--native-js`. A locked page (`apps/desktop/sandbox.c`) may not make executable memory, and
that stays so. Its code comes from another process: Windows checks the process that maps the memory, not the one that
gets it.

**Who does what.** The page writes the operations of a kernel into one shared page and sets an event. The *maker*, a
process of its own, copies them, runs the validator, compiles, and maps the result into the page, to read and run
(`bb_kernel_serve` in `kernel.c`). Its own writable view is gone by then. The page gets no handle to that memory.

**When.** The starter makes the shared page and the events (`pagehost_native_js`) and waits (`watch`). The page's first
kernel sets an event, the starter starts the maker, and the interpreter goes on until it is there. If it can't start,
ends, or doesn't answer within 2 seconds, the page has no new kernels from then on; those it has still run. The maker
ends with its page.

**What the maker may do.** The page's lock without the rule about new code, in a container, a job (64 MB) and under a
name of its own, with one capability that opens nothing. It has no pipe of the window, files, registry or network. Its
handle to the page allows `PROCESS_VM_OPERATION` and `SYNCHRONIZE`: to map memory there, but not to read or write any.

**What it checks.** All from the page is hostile. The number of operations, the mode, each operation and each reference
are checked on a copy. A page gets 1024 kernels at most, which is 4 MB.

**Tested in plain C on Windows 11.** `tests/jsjit/maker.c`: all kernels run; the page can't make code writable while it
can run (it can turn it into a private copy to write to, which then never runs again); broken and 20,000 random requests.
`apps/desktop/sandbox_native_test.c`, in the real lock: nothing starts without a hot loop, the first request doesn't
wait, a maker that is ended, and its end with the page. `probe-sandbox` tries the lock of both. Six million random
requests also went through the compiler with checks for undefined behavior; they found one read outside an array, now
fixed. The engine's side isn't compiled yet.

**What it costs.** One more process for a page with a hot loop: 0.9 MB of its own in the C test, on top of 4 KB for each
kernel. It leaves before the engine's `main`; with that it would be up to 3.6 MB. Measure it again in the real program.
It was there after 40 to 60 ms, on a busy PC, and took 0.1 to 0.2 ms for a kernel.

**Risks.**
- A mistake in the compiler, which reads what a taken-over page wrote. It is small (80 words in, one page out) and the
  maker is locked too. Somebody who takes over both can run any code in the page's process, still inside its lock.
- Numbers from a script stand in the code. The maker refuses those of more than one byte, which leaves loops with larger
  ones to the interpreter until such numbers are hidden. In a run over random kernels, which a time limit cut short,
  changing one operation gave no four bytes in a row more than 163 different values, so at most one byte is free.
- A kernel must not be freed while it runs. One thread has to do both.

**For the window.** A setting "Faster JavaScript (experimental)", off, which adds `--native-js` to `serve` for new pages.

**What it brings.** Only what kernels bring: loops over integers and simple callbacks over arrays. Ordinary code, which
fills Speedometer and most of Octane, needs the next tier (`JS-NEXT-TIER.md`), and that one works on the page's heap.
Its requests would be larger, and a mistake in its code could damage the heap. This path is a condition for it.
