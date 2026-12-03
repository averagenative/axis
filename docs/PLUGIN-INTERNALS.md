# How plugins work inside

This page is for people who change Axis. It says what the parts under
`src/plugin` are, what must hold, and how to add an event or a decision.

## The parts

| File | What it does |
| --- | --- |
| `axis-fault-guard.c` | recovers a call that crashed |
| `axis-plugin-thread.c` | runs a call on a thread of its own, with a deadline |
| `axis-plugin-journal.c` | remembers, in a mapped file, what is being called |
| `axis-plugin-trust.c` | opens folders and files that nobody else can change |
| `axis-plugin-compile.c` | compiles a source with crispy |
| `axis-plugin-manager.c` | finds, approves, loads, starts and stops plugins |
| `axis-plugin-hook.c` | asks them for decisions, and holds what they guard |
| `axis-plugin-deliver.c` | delivers events |
| `axis-plugin-host.c` | the functions they call |
| `axis-plugin-provider.c` | their kinds of indexer, client and details provider |
| `axis-plugin-catalogue.c` | what there is to hear and to decide |
| `axis-plugin-text.c` | texts from outside |

## A call that crashes

The guard is gowl's idea: `sigsetjmp()` before the call, `siglongjmp()` from
the handler. These things were added, and each has a test that fails without
it:

- It recovers only when every frame from the fault to the call is the plugin's
  own code, and one of them is. The innermost one or two may be functions of the
  C library that only read or write memory (the string functions and their
  `_FORTIFY_SOURCE` forms, which call those). The handler walks the stack to
  find out, bounded by the thread's stack and going up it only. A frame of any
  other library may hold that library's lock, and no list of locks to try
  afterwards would be whole: GLib's table of quarks, its types, and the time
  zone each froze Axis after a crash that had been "contained".
- A fault where no function is (a call through a NULL or wild function
  pointer) is taken as the calling function's, at the return address the call
  left (`[rsp]` on x86-64), when that is in the plugin's code; the context is
  put back for the crash report otherwise. A tail call through NULL from the
  function Axis called leaves Axis's return address, and ends Axis.
- The leaves are those `find_leaves()` names: `strlen`, `strnlen`, `strcmp`,
  `strncmp`, `strcasecmp`, `strncasecmp`, `strchr`, `strrchr`, `strchrnul`,
  `strstr`, `strcpy`, `strncpy`, `stpcpy`, `strcat`, `memcpy`, `memmove`,
  `memset`, `memcmp`, `memchr`, `rawmemchr`, and the `__*_chk` forms of the
  copying ones. Any other function of the C library is not one (`strdup`
  allocates; `strspn` and a plain `strncat` are not on the list).
- The walk must take no lock: libgcc finds unwind data through
  `_dl_find_object()` (glibc 2.35 and later). Where that is missing, the guard
  is not set up, and `axisd` starts as with `--no-plugins`, saying why.
- Only x86-64. On aarch64 the guard refuses to be set up: under qemu-user a
  walk ended early where the alternate signal stack lay above the thread's
  stack (`axis-fault-guard.c`, the stack bound), and a NULL write was
  recovered 2 times of 6. It stays refused until that is fixed and the plugin
  tests have run on an arm64 machine.
- The function that calls the plugin (`invoke_body()`) copies what it returned
  under `axis_fault_guard_set_copying()`: a bad pointer there is the plugin's,
  though no frame of its is on the stack. It must not tail-call the plugin.
- Everything else ends the process with the crash report: `abort()`, what the
  C library reports as damaged memory, a fault in the host's functions, one
  that another process sent. The journal names the plugin for a fault in its
  call (1), and records a fault in a host function as Axis's own (2), which
  is not the plugin's at first; three such ends in a row during its calls
  (`AXIS_PLUGIN_MAX_UNCLEAN`, with no clean run between) put it in
  quarantine, as what it gives Axis or memory it damaged may be the cause. A
  call that was given up is marked, and does not count against its plugin if
  the process dies while it runs.
- It runs on a stack of its own, so that a stack overflow is recovered.
- Nothing is allocated or logged in the handler, and the guard is disarmed
  before the crash report, which may fault itself.
- A thread that crashed is not used again. Of one that did not, the signal mask
  and the floating-point state are put back.
- After a crash, another thread proves that the C library's locks and the
  loader's can still be had, while the one that crashed waits, with a deadline.
  A standard stream's lock is waited for only when the thread that crashed
  holds it (glibc's lock says who does): a healthy thread that writes to a
  full pipe is not the crash's. What cannot be proved free in time ends the
  process.
- SIGTERM, SIGINT, SIGHUP and SIGPIPE are put back whatever a call did to them;
  SIGCHLD when its handler was taken away or it was ignored (GLib sets one of
  its own the first time it watches a child). A SIGCHLD handler where Axis had
  none becomes Axis's only when it is the function that GLib set for another
  signal that Axis watches; any other is left in place, and never taken as
  Axis's. SIGPIPE ignored where Axis had the default becomes Axis's: GLib
  ignores it when the first socket is made, and ignored it does no harm.
- A call runs with a `GMainContext` of its thread's own as the thread's
  default, which nobody runs: GIO's asynchronous calls of a plugin never reach
  Axis's main loop.
- What is put back is Axis's own handlers, as they were before the first call
  and as `_changed()` reads them after each change of Axis's own, never what
  is found after a call began, which may be a call's doing, given up or not.
  Who of several running plugins replaced a signal handler is not known: the
  handler is put back, and only a call that ran alone is blamed. A call ran
  alone when no call of another plugin ran at any time during it, a call that
  was given up and still runs included.
- Axis changes these handlers itself: GLib's handler of SIGTERM and SIGINT
  comes with a `g_unix_signal_add()` and goes with its source, which removes
  itself when the signal arrives. `axisd` brackets each such change with
  `axis_plugin_thread_signals_changing()` and `_changed()`; meanwhile a call
  that ends is neither blamed nor has anything put back, and `_changed()`
  reads Axis's handlers afresh. Code that adds a signal source in `axisd` goes
  through `add_signal_source()` and `remove_signal_source()` for this reason.

The stack is rewound, not unwound: what the call had allocated is lost, and a
lock of the plugin's own stays taken. This is why the plugin is not called
again until a person says so.

## A call that does not return

The caller waits until the deadline, and then leaves the thread behind. It is
never interrupted: a thread that is stopped at an arbitrary place may hold
`malloc`'s lock. What the abandoned call uses (its fields, its answer, the
plugin's tables, the database pool) is never freed. A call that is in the
database when its time is up (`AxisPluginCallWatch`, set by the host's
functions) is waited for a quarter of a second at a time, up to
`AXIS_PLUGIN_DATABASE_MS` in all. Given up while one request to the database
has lasted `AXIS_PLUGIN_DATABASE_STALL_S` or longer, the call is the
database's stall (`AXIS_PLUGIN_CALL_STALLED`): it is abandoned as any other,
and the plugin stays in service; a plugin that loops over short requests is
taken out of service. An abandoned call's host functions refuse it
(`axis_plugin_may_act()`). A plugin that is taken out of service has its other
calls refused too, and its scripts ended (its epoch changes, its cancellable is
cancelled), as when a person switches it off. At 12 lost threads a plugin's
calls are refused; at 32 every plugin's, until a restart.

## What must hold

1. A plugin is never called while a database connection is held, or inside a
   transaction. `axis_plugin_invoke()` raises a critical if one is
   (`axis_db_pool_held_here()`), and criticals fail the tests.
2. A plugin gets copies, and never a structure of Axis's.
3. What is hashed is what runs: the file is read once, and the bytes that were
   hashed are put in sealed memory and loaded from there, never by a path. A
   source is compiled in a folder of its own, and an object that was kept is
   used only when its own SHA-256 is the one that was noted then.
4. An object is first loaded in a child process. A constructor that crashes or
   hangs does it there.
5. A plugin makes Axis more careful, never less. A decision is asked for after
   Axis's own checks said yes.
6. Where a file could be lost, a plugin that cannot answer holds it. Who is
   asked, and who cannot answer, are found in one look under one lock: a plugin
   that is being started anew is the second and never neither. After the stop,
   what was guarded is held. Ask again right before the step on the disk, when
   anything that takes long came in between.
7. A trigger never fails the change that it is on (but a statement that is
   cancelled, by a timeout of the database, is cancelled with its triggers).
8. Objects are never unloaded, and nothing in `axis-worker` or `axis-portal`
   is of plugins (`tests/check-worker-link.sh`, `tests/check-portal-link.sh`).

## Events

Triggers write events (`data/migrations/0101_plugins.sql`). The plan for this
change had calls at about forty places in the code. Triggers were chosen
instead, because much of what changes a state does so with a set-based
statement that no such call would see, and because a transaction that is tried
again would have to be told apart from one that was not.

To add an event:

1. Add it to `axis-plugin-catalogue.c`.
2. Write a migration with the trigger, or add to one. Put the body in a block
   that ends with `EXCEPTION WHEN OTHERS THEN RAISE WARNING`, and begin with
   `plugin_wants()`, so that it costs nothing while nobody listens and during
   a migration (`axis.migrating`). On a table that statements change many rows
   of at once, write it for each statement, with transition tables, and pass
   the rows to `plugin_emit_rows()`: one block and one insert for all of them.
   The outbox has no foreign keys, so that nothing is checked for each event.
3. Add its case to `tests/test-plugin-events.c`: it must be told once, with
   its fields, and not when the change is rolled back or changes nothing.
4. Describe it in [Plugin events and decisions](PLUGIN-EVENTS.md). The test
   fails until you do.

Deliveries run on threads of the manager's, not as jobs: a script may run for
an hour, and a job that long would hold a place in a queue.

## Decisions

To add one:

1. Add it to `axis-plugin-catalogue.c`, with what happens when a plugin cannot
   answer.
2. Call `axis_plugin_ask()`, or `axis_plugin_guard()` where a file could be
   lost. Both cost one atomic read when no plugin has the hook. Release the
   database connection first. If the answer must be the same when the work is
   tried again, keep it (as `plugin_name` does).
3. Test it at the place where it is asked: a plugin that says yes, no,
   crashes, hangs, is missing. For one that guards a file, compare the file's
   bytes.

Two things to know of those there are. `replace.before` of an import is asked
for while the volume guard is held, so it delays other writes to that disk by
up to the plugin's deadline. And what an import was denied by a plugin can be
overridden by a person, because it is theirs: that no, of that plugin, of that
import or that very file, and nothing else. What cannot answer is held all the
same.

## The compiler

crispy is a submodule (`deps/crispy`). Only its compiler interface and its
cache are built in, with Axis's warnings. `axis-plugin-compile.c` implements
the interface itself: crispy's own runs the compiler through a shell, with no
limit of time and with the daemon's environment. The compiler is run with
`axis_probe_run()`: no shell, a deadline, limits, an environment of its own,
and the helper programs' sandbox with the profile `AXIS_SANDBOX_COMPILE` (it
writes its private folder, and `TMPDIR` is that folder). Scripts run with
`AXIS_SANDBOX_SCRIPT`, or none when an administrator chose unconfined; the
trial load with the probe profile. The supervisor of a script is started
before the sandbox is entered, so that it may reap and end what the script
leaves behind. The header's hash is
part of the cache's key, so a new interface makes every object anew.

## What was tried and given up

- **Recovering damaged memory.** The C library aborts with its lock held, and
  the next allocation waits for it for ever.
- **Probing for a held lock on the thread that crashed.** The C library's locks
  are recursive there, so it always succeeds.
- **Interrupting a call that takes too long.** See above.
