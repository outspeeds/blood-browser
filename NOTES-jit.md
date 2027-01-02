# JIT job notes (1 January 2027, not committed)

## State
- GREEN full desktop build: run 53142498929 (kernels off unless `pagehost --kernels`). Its commit and all before it
  are mergeable. Newest pushed commit adds ThinLTO to apps/desktop/build-x64.sh (build job's file) - being tested.
- Compiler WORKS on Windows (jsbench, run 53142465233): loops.js 7.46 -> 0.91 ms, for-of 2.44 -> 0.37 ms, others
  the same. Tier gap steady: 2.04x jitless with it, 2.08x without. Library loads already beat Node by 1.6 to 2.2x.
- Test262 on/off on Windows: not run yet (wrong file name in run 53142465233, fixed in the newest commit).
- Uncommitted or unpushed: short call path for arrows and sloppy functions (interpreter.blood), untested.
- Found: Blood leaves one-line accessors as real calls across files; only link-time optimization removes them.
- Local profiling: scratchpad/jit-work/prof.py EXE names reps (samples RIP with samp.exe, symbols from nm).

## For the sandbox job
It uses ON(36) = strict no-dynamic-code, so kernels stay off in a locked process. They need 3 << 36
(always on, threads may opt out). That weakens the lock: a decision for main or the user. A locked process also gets
no environment, so only --kernels reaches it. See "On Windows" in docs/JS-JIT.md.

## Measured on this PC (busy), older engine without kernels; ms per call, steady
kernel: ours / Chrome --jitless / Chrome
prop_mono 6.57/3.42/0.115, prop_poly 6.00/2.96/0.089, call_fn 15.7/6.61/0.108, call_method 10.6/4.84/0.170,
closure 6.25/2.15/0.336, alloc 11.5/5.46/0.022, array_iter 2.95/2.41/0.058, array_hof 8.15/1.78/0.412,
spread 24.9/6.03/1.05, try_catch 12.1/2.86/0.80, search_regex 96.5/32.5/11.5, search_includes 122/30.9/11.8.
Single samples, so rough. vdom never reported in the full run; single calls took 11 to 29 ms (jitless about 3.5).
The last script (tg3.mjs) timed out on every kernel: unexplained, probably my script, not evidence about the engine.

## Learned
- The existing tier only compiles integer loops and array callbacks, on a worker, through a mailbox. Ordinary page
  code gains nothing from it. The gap above is the interpreter's.
- A tier that runs on the page's own thread is blocked by the language: stored fn(...) values can't call services,
  so dispatch can't reach native code without `needs` through the whole engine. An option is to lend the heap and
  stack (Vec moves are cheap) to the worker for long loops; each trip costs a thread handoff (not measured).
- The heap never moves, values are NaN-boxed 64-bit words, bytecode is register-based: good for a later tier.

## Next
1. Read both runs; fix; then a push without [check only] for the desktop build.
2. Compare Test262 on/off on Windows (js-test262-windows), and the perf profile (js-results-linux).
3. Improve the interpreter where the profile points: spread, array_hof, try_catch, search_*, calls first.
4. Write the next tier's design document before building it.
Scripts: scratchpad/jit-work (tg.mjs drives pagehost and headless Chrome; needs a pagehost copied there as old.exe).

## State, 1 Jan, after the sandbox merge
- 6ed4b31 (merge of 856b0a7) pushed; desktop run 53150660159 must be green, then send it to main.
- LTO numbers: run 53147977496 (report to main and the build job).
- Local only, never compiled: 43d1794 (profile.sh, PROFILE=, profile.yml), 3d0df2e (short call path, js-engine.yml uses LTO=thin).
  Push both once the two runs above are over: a push cancels the desktop run.
- Test262 off/on: 103,327 / 103,330 of 103,970; 5 differ, all at the time limit, same on replay (run 53147452410).
- compare-builds.py can't open its local pages on Windows since the sandbox merge; compare pictures on Linux or find another way.
- Later: ab68268 green and sent to main (run 53159981418). Test262 identical off/on (103,320), run 53155252640.
- LTO: load -3%, first picture -5%, JS -12%, exe -2.7 MB, link 2m24 -> 5m04, 311/311 pictures same (run 53155252626).
- Profile build: 664e639, training in apps/desktop/train.mjs, measured in run 53164701338 on the pre-sandbox engine.
- Next: read that run; then calls/push_frame, dispatch decoding (wide instructions, spills of pc/base), spread, richards/deltablue
  before and after 3d0df2e on one machine (js-engine.yml only compares plain and LTO builds of the same source).

## 1 January, 22:42 (work/jit-2)
- 07a5bb56 kernels made by another process: tested in C, not connected. Needs the user's yes, then a maker role in sandbox.c (sandbox job, b35506f1), handles, probe-sandbox. 
- b4181f71 long scripts go on, question "slow" [uncompiled]; window job (ab52727c24279d0a9) has the window's part. Test Kraken and Octane.
- e283e108 + 9b5b2831 large answers count towards the page's memory [uncompiled].
- Next: compile all of it; "Go to file" on rust-lang/rust; Amazon's 6 s promise callback (interpreter); then docs/JS-NEXT-TIER.md.

## 1 January, 23:27 (work/jit-3, from jit-2 with the cloud's sandbox-2 merged)
- `--native-js` is connected, off by default: maker process in sandbox.c, tested in C in the real lock; Blood side [uncompiled].
- Next: compile; run probe-sandbox and sandbox_native_test.c on the real exe; measure the maker's memory there.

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
