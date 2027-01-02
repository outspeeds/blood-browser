# Workers that don't block their page

A design, not built. Workers share the page's thread today: each has a `js.Runtime` of its own (heap, stack, frames),
and the page runs one task of one of them at a time. A long task in a worker therefore stops the page. GitHub's file
finder searches every file name of a repository in a worker, in a single task.

Measured on Windows: an idle worker adds about 0.85 MB to its page (0, 4 and 12 workers: 11.5, 15.5 and 21.7 MB).

## The two ways

| | (a) Pause in the middle of a script | (b) A thread for each worker |
|---|---|---|
| The page | gets a turn every few ms | is never stopped by a worker |
| Total time of the work | the same, plus the page's turns | the same, but next to the page on another core |
| Memory per worker | as today; what is paused already lies in the worker's own runtime | today's, plus a thread's stack, a `Host` of its own and copies of what the page shares; not measured |
| Shared state | stays on one thread, no change | has to be split or asked for through messages (below) |
| Sleeping tabs | a paused worker is at rest, so the page can sleep at once | each thread has to stop first, and packing memory must wait for all |
| Windows lock | no change | threads are allowed (the engine has some), no new right is needed |
| Main risk | natives that call back into script can't be paused; order of events | data races, shutdown, debugging; a language that forbids sharing means much is rewritten |

## Is (a) free for normal scripts?

Yes, for the stopping itself. Loop heads and calls already count down `rt.fuel` and call `Runtime.poll` when it runs
out, and `poll` already reads the clock now and then for the time limit. A pause needs one more flag there.

Leaving the script is the harder part. Frames, handlers and registers of script functions are in vectors of the
runtime, so a pause can leave them where they are and return from `dispatch`. But a native that calls a script function
(`filter`, `sort`, `replace` with a function, getters, `toString`) has its own state on the machine stack, and below it
runs a second `dispatch`. That can't be left. **GitHub's search is exactly this case: a `filter` and a `sort`, each with a
function.** Loop heads and calls alone would not have helped it.

So (a) also needs the common callback natives as script functions of the engine, whose loop is ordinary bytecode:
`filter`, `map`, `forEach`, `some`, `every`, `find`, `findIndex`, `reduce`, `sort`. It may make them faster too, since
each call from native to script sets up a new `dispatch`; that has to be measured. Inside any other native the worker
runs on until it returns, as today.

## What (b) would have to split

The engine has one `Host`, which moves into whichever runtime is running. Workers use these parts of it: the list of
workers and their mail, ports and broadcast channels, blob addresses, the network handle and its waiting requests, timers
and the task queue, IndexedDB and storage, security policies, the limit for the page's memory, developer tools, and for
canvases fonts and the graphics pool. Messages are the easy part: they already cross as a flat copy without pointers.

## Proposal

(a) first. It solves the blocking without a new thread and with almost no memory. (b) would not need its pause, but
would still gain from step 3 if that makes callbacks faster.
It does not make a search finish sooner. If a large repository still feels slow afterwards, (b) is the next step.

1. Entry points. A worker's task starts a script in four places: its first script, a message or other event, a timer, a
   promise job. Write what comes after the script returns (next listener, promise jobs, end of the task) as a step of its
   own, so that it can run later. No pause yet; nothing may change.
2. The pause, for workers only. At a poll, if the task has run for 5 ms and only one `dispatch` is active, save the
   program counter and return "paused". The page gets its turn, then the same runtime goes on. Until the task ends the
   worker takes no other one. `terminate()` drops it. The time limit counts only the worker's own time.
3. The callback natives above as script functions, first in workers. Test262 must give the same results; if they are also
   faster, use them in pages.
4. Measure the longest block on github.com/rust-lang/rust and python/cpython, and a typed letter meanwhile.
5. Only then decide about (b), beginning with workers that only compute, everything else asked from the page.

Tests: a worker that never ends while the page's timer keeps ticking; `terminate()` during a pause; an exception thrown
after one; order of messages and promise jobs the same with a pause at every poll as with none.
