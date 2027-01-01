# Desktop page host

`pagehost.exe` is the engine side of an experimental desktop browser. The window is a separate program.

- `pagehost serve` keeps one page alive and talks to the window over standard input and output.
- `pagehost probe URL OUT.png` opens a page, saves a picture and prints how long things took.

The Desktop engine workflow builds it for Windows x64 on every push to the `desktop` branch.
It has no sandbox and no security audit, so only open pages you trust.

This is an unofficial fork of [Blood Browser](https://github.com/context-dot-dev/blood-browser).
The request loop comes from [pull request 1114](https://github.com/context-dot-dev/blood-browser/pull/1114) by Viswanath129.
