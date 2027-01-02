# Desktop page host

`pagehost.exe` is the engine side of an experimental desktop browser. The window is a separate program.

- `pagehost serve` keeps one page alive and talks to the window over standard input and output.
  The messages are described in `pkg/pagehost/wire.blood`.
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

## The network in a process of its own

`pagehost serve --apart` is the first step, and off unless the window asks for it. The starter then starts two locked
processes, each in a container and a job of its own:

- **The page** has no internet, no registry, no font index and no filter lists. Its only capability opens nothing.
- **The network** (`network`) has what a page process has today. It never runs a script or takes a page apart.

They share two pipes and nothing else. Over them go `net.Cmd` and `net.Event` as bytes (`pkg/net/line.blood`), passed on by
a thread for each direction (`pkg/netfar`). The network believes nothing it reads: every length is checked before memory
is taken for it, and a message that makes no sense ends both. What only tools and the user may ask isn't on the pipe:
files of their choice (the network reads only fonts it listed itself), other proxies, bad certificates, the whole cookie jar. `sandbox_apart_test.c` shows what is refused.

What a taken-over page can still do there: load any address, and name any site as the one that asks. So next:

1. **One site per pipe.** The window names the site before the first address. The starter hears that request first and
   tells the network over a third pipe that the page has no end of. It counts once. The network then decides by that
   site, not by what a request says, about cookies, CORS and cross-site state.
2. **Redirects stay in the network.** Today each one of a page goes back to the page's process, which asks for the next.
   When a page leaves its site, the network tells the window, which starts new processes.
3. **Cookies stay there**, those that scripts may not read above all. The keeper hands them to the network, not to the
   page, and the page's commands to load, clear and list whole cookies leave the pipe. Until then it can put in any.
4. **One network for all pages**, which shares connections and the cache and saves a process for each tab.

This is an unofficial fork of [Blood Browser](https://github.com/context-dot-dev/blood-browser).
