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
  own code. The innermost may be a function of the C library that only reads or
  writes memory. The handler walks the stack to find out. A frame of any other
  library may hold that library's lock, and no list of locks to try afterwards
  would be whole: GLib's table of quarks, its types, and the time zone each
  froze Axis after a crash that had been "contained".
- Everything else ends the process with the crash report, and the journal names
  the plugin: `abort()`, what the C library reports as damaged memory, a fault
  in the host's functions, one that another process sent.
- It runs on a stack of its own, so that a stack overflow is recovered.
- Nothing is allocated or logged in the handler, and the guard is disarmed
  before the crash report, which may fault itself.
- A thread that crashed is not used again. Of one that did not, the signal mask
  and the floating-point state are put back.
- After a crash, another thread proves that the C library's locks and the
  loader's can still be had, while the one that crashed waits, with a deadline.
- Who of several running plugins replaced a signal handler is not known. The
  handler is put back, and nobody is blamed.

The stack is rewound, not unwound: what the call had allocated is lost, and a
lock of the plugin's own stays taken. This is why the plugin is not called
again until a person says so.

## A call that does not return

The caller waits until the deadline, and then leaves the thread behind. It is
never interrupted: a thread that is stopped at an arbitrary place may hold
`malloc`'s lock. What the abandoned call uses (its fields, its answer, the
plugin's tables, the database pool) is never freed. At 32 lost threads no
plugin is called any more until a restart.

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

Triggers write events (`data/migrations/0095_plugins.sql`). The plan for this
change had calls at about forty places in the code. Triggers were chosen
instead, because much of what changes a state does so with a set-based
statement that no such call would see, and because a transaction that is tried
again would have to be told apart from one that was not.

To add an event:

1. Add it to `axis-plugin-catalogue.c`.
2. Write a migration with the trigger, or add to one. Put the body in a block
   that ends with `EXCEPTION WHEN OTHERS THEN RAISE WARNING`, and begin with
   `plugin_wants()`, so that it costs nothing while nobody listens.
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
cache are built in. `axis-plugin-compile.c` implements the interface itself:
crispy's own runs the compiler through a shell, with no limit of time and with
the daemon's environment. The compiler is run with `axis_probe_run()`: no
shell, a deadline, limits, and an environment of its own. The header's hash is
part of the cache's key, so a new interface makes every object anew.

## What was tried and given up

- **Recovering damaged memory.** The C library aborts with its lock held, and
  the next allocation waits for it for ever.
- **Probing for a held lock on the thread that crashed.** The C library's locks
  are recursive there, so it always succeeds.
- **Interrupting a call that takes too long.** See above.
