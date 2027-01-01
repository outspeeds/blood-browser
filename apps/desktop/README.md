# Desktop page host

`pagehost.exe` is the engine side of an experimental desktop browser. The window is a separate program.

- `pagehost serve` keeps one page alive and talks to the window over standard input and output.
- `pagehost probe URL OUT.png` opens a page, saves a picture and prints how long things took.
- `pagehost probe-sandbox` tries to get out of the lock described below. It passes when everything is refused.

The Desktop engine workflow builds it for Windows x64 on every push to the `desktop` branch.
It has had no security audit, so only open pages you trust.

`pagehost prepare` does once what the first page on a PC would otherwise wait for: it makes the font index, and
Windows checks the new program meanwhile. Run it after installing.

## The lock

Every page runs in a process that can't read or write the user's files, start programs, open other processes
(pages included), add executable memory, use windows or the clipboard, or connect to this PC or the local network.
`sandbox.c` says how. If Windows can't lock the process, no page opens. Websites on this PC (`localhost`)
and in the local network don't open for the same reason, and the page says so at once. That covers every address that isn't public, also
100.64.x.x to 100.127.x.x, which Tailscale and some internet providers use. What a page process still has, and why:

- **The internet**, and Windows' name lookup, because the page's requests start here.
- **System fonts and libraries**, to read only. Fonts installed for one user only are out of reach.
- **An index of those fonts**, to read only, in `%LOCALAPPDATA%\blood-browser\pages`. Without it every page would
  read all fonts again. A locked process without a page makes it when fonts change.
- **The filter lists** of the window, `lists.bin` in `%LOCALAPPDATA%\blood-browser`, to read only.
- **Reading the registry**, the user's part included. Windows' sockets and its list of trusted certificates need it.
  It can hold personal settings, so this is the most important thing left to close.
- **2 GB of memory**, and its pipes to the window.

Certificates that Windows hasn't downloaded yet are asked for on a thread of the same process.

## Next: the network in a process of its own

One network process for the whole browser would close the registry and the internet to pages:

1. It runs in the same kind of lock, with `internetClient` and `registryRead`. Pages then get no capabilities.
2. The window starts it and gives each page process one pair of pipes to it. The page's site is fixed by the
   window when the pipe is made, never by what the page says.
3. The messages are `net.Cmd` and `net.Event`, which already separate the page from its I/O thread. They get a
   binary form with a length limit, and the network process checks every field.
4. Cookies, the cache, CORS, private addresses and block lists are decided there. Connections, certificates and
   the cache are then shared by all pages, which saves memory and handshakes.
5. Fonts come from there as read-only shared memory, so page processes need no files at all.

It is done when `probe-sandbox` also refuses the registry and every connection, and pages load as fast as before.

This is an unofficial fork of [Blood Browser](https://github.com/context-dot-dev/blood-browser).
The request loop comes from [pull request 1114](https://github.com/context-dot-dev/blood-browser/pull/1114) by Viswanath129.
