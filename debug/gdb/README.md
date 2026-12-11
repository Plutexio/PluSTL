# GDB pretty printers for PluSTL

GDB pretty printers that show PluSTL containers and smart pointers in a readable form
instead of their raw fields (`mData`, `mSlots`, `control`, …).

## Files

| File | Types |
|---|---|
| `gdb_plustl.py` | `Plu::DynamicArray<T>`, `Plu::StaticArray<T,N>`, `Plu::Queue<T>`, `Plu::HashMap<K,V>`, `Plu::HashSet<T>`, `Plu::Path`/`PathW` (`BasicPath`), `Plu::MoveOnlyFunction<Sig>`, `Plu::TOwningPointer<T>`, `Plu::TUsePointer<T>` |
| `gdb_plustl.py` (concurrent) | `Plu::ConcurrentArray<T,ChunkSize,MaxChunks>`, `Plu::ConcurrentQueue<T>`, `Plu::ConcurrentRingQueue<T,SlotCount>`, `Plu::ConcurrentHashMap<K,V>`, `Plu::ConcurrentHashSet<T>`, `Plu::ConcurrentString` |
| `gdb_plustring.py` | `Plu::String`/`StringW` (`BasicString<CharT>`) — tells SSO from heap storage |

## What they show

```
DynamicArray [size=3, cap=4] = {10, 20, 30}
StaticArray [size=4] = {1, 2, 3, 4}
Queue [size=7, cap=8, head=2] = {2, 3, 4, 5, 100, 101, 102}
"short" [len=5, cap=23, SSO]
"/home/user/projects/some/file.txt" [len=33, cap=33, heap]
HashSet [size=3, cap=16, deleted=0] = {2, 1, 3}
HashMap [elements=2, buckets=8] = {[200] = "two hundred", [100] = "one hundred"}
TOwningPointer @ 0x55…e020 [strong=1, uses=1] = {pointee = {a = 7, b = 9}}
TUsePointer @ 0x55…e020 [strong=1, uses=1] = {pointee = {a = 7, b = 9}}
MoveOnlyFunction<int(int)> = empty
MoveOnlyFunction<int(int)> -> main::{lambda(int)#1}

ConcurrentArray [size=3, cap=4, chunks=2] = {{a = 1, b = 2}, {a = 3, b = 4}, {a = 5, b = 6}}
ConcurrentQueue [size=2, cap=4, head=0] = {7, 8}
ConcurrentRingQueue [size=3, cap=3, head=2] = {3, 4, 5}
ConcurrentHashMap [size=3, buckets=64, locked-stripes=1] = {[2] = "two" [len=3, cap=23, SSO], [1] = "one" [len=3, cap=23, SSO]}
ConcurrentHashSet [size=2, buckets=64] = {11, 12}
"shared text" [len=11, cap=23, SSO]
```

- `strong` = number of `TOwningPointer`s (strongCount).
- `uses` = number of live `TUsePointer`s (`weakCount - 1`, i.e. without the owners'
  collective reference). An expired object shows `<expired>`; an empty pointer `= nullptr`.
- Strings show `len`, `cap` and whether they sit in the SSO buffer or on the heap.
- Map entries (`HashMap`, `ConcurrentHashMap`) are children named after their key —
  `["alpha"] = 1`, `[0x7ffd…] = 3` — so IDE variable views show the key instead of an index.
  String and path keys drop the `[len=…, cap=…]` suffix.
- `MoveOnlyFunction` names the stored callable, read from the symbol of its `VTableFor<F>`.

### Concurrent containers

The printers read the containers without taking their locks: what you see is a snapshot of
memory while the program is stopped, which is consistent only when no thread was stopped in the
middle of a write.

- `ConcurrentArray` lists the committed prefix (`size` = `mCommitted`). `in-flight=N` appears
  while `N` pushes have reserved an index but not finished constructing the element; those
  slots are not shown. `cap` = allocated chunks × `ChunkSize`.
- `ConcurrentQueue` shows the `Queue` behind its mutex; `ConcurrentRingQueue` shows the slots
  between head and tail, `cap` is the usable depth (`SlotCount - 1`).
- `ConcurrentHashMap` / `ConcurrentHashSet` add `locked-stripes=N` when some of the 64 stripe
  spinlocks are held — the first thing to look at when threads hang in `Visit`/`Insert`.
- `ConcurrentString` prints like the `String` it guards.

## Loading

Paths below assume PluSTL is checked out as `PluSTL/` in your project root (e.g. as a git
submodule) — adjust them to wherever it lives.

### `.gdbinit` in the project root

```
source ./PluSTL/debug/gdb/gdb_plustl.py
source ./PluSTL/debug/gdb/gdb_plustring.py
```

The paths are relative, so GDB has to start in the project directory, and GDB only reads a
project `.gdbinit` from a directory allowed by `auto-load safe-path`.

### By hand in a GDB session

```gdb
source /path/to/PluSTL/debug/gdb/gdb_plustl.py
source /path/to/PluSTL/debug/gdb/gdb_plustring.py
```

### CLion — the usual "I only see raw fields" problem

CLion runs its **own bundled GDB** (`…/clion/bin/gdb/linux/x64/bin/gdb`) and does **not**
source the project `.gdbinit`: `auto-load safe-path` blocks it, and on top of that relative
`./PluSTL/debug/gdb/…` paths do not resolve when the debugger's working directory is not the
project directory.

The fix, independent of the working directory, is an entry with absolute paths in
**`~/.gdbinit`**, which CLion's bundled GDB reads on startup:

```gdb
add-auto-load-safe-path /path/to/your/project
source /path/to/PluSTL/debug/gdb/gdb_plustl.py
source /path/to/PluSTL/debug/gdb/gdb_plustring.py
```

If you still see raw fields after that, check two CLion settings and restart the debug session:
1. **Settings → Build, Execution, Deployment → Debugger → Data Views → C/C++** →
   enable *"Enable Python renderers / GDB pretty printers"* (without it the Variables view
   ignores the printers even when they are loaded).
2. **Settings → Build, Execution, Deployment → Debugger** → the option to load `.gdbinit`
   (where your version has it) must be enabled.

To verify: open the GDB console tab in a debug session and type `print yourVariable` — at
startup you should also see the message "PluSTL pretty printers loaded: …".

### VS Code (cppdbg)

In the configuration in `launch.json`:
```json
"setupCommands": [
  { "text": "source ${workspaceFolder}/PluSTL/debug/gdb/gdb_plustl.py" },
  { "text": "source ${workspaceFolder}/PluSTL/debug/gdb/gdb_plustring.py" }
]
```

## Implementation notes

- The printers read fields by the names used in the PluSTL headers. After a container's
  layout changes, the matching printer has to be updated:

  | Header | Fields read |
  |---|---|
  | `Array/Array.h` | `mData`, `mSize`, `mCapacity` |
  | `Array/StaticArray.h` | `mData[N]` |
  | `Queue/Queue.h` | `mData`, `mCapacity`, `mHead`, `mSize` (element `i` is at `(mHead + i) % mCapacity`) |
  | `HashMap/HashMap.h` | `mBuckets`, `mBucketCount`, `mElementCount`, `Node::Storage` (raw `std::pair`), `Node::Next` |
  | `HashSet/HashSet.h` | `mSlots`, `mCapacity`, `mSize`, `mDeletedCount`, `Slot::Storage`, `Slot::State` (`Occupied` = 1) |
  | `Path/Path.h` | `mPath` |
  | `String/String.h` | `mLength`, `mCapacity`, `mSsoBuffer`, `mHeapData` |
  | `Functional/MoveOnlyFunction.h` | `mVTable` (its symbol is `VTableFor<F>`) |
  | `Pointers/ControlBlock.h` | `control` → `ptr`, `strongCount`, `weakCount` |
  | `Concurrent/ConcurrentArray.h` | `mChunks[]`, `mCommitted`, `mReserved`, `mAllocatedChunks`, template argument 1 (`ChunkSize`) |
  | `Concurrent/ConcurrentQueue.h` | `ConcurrentQueue::mBuffer`; `ConcurrentRingQueue::mSlots[]`, `mHead`, `mTail` |
  | `Concurrent/Detail/StripedHashTable.h` | `mBuckets`, `mBucketCount`, `mSize`, `mStripes.mStripes[].Lock.mFlag`, `Node::Entry`, `Node::Next`; map entries are `KeyValueEntry{Key, Value}` |
  | `Concurrent/Detail/SharedGuarded.h` | `mValue` |

- Atomics (`std::atomic<…>`) are read by descending into their first data member until a
  scalar is reached, so the same code works for libstdc++ (`_M_i`, `_M_b._M_p`) and libc++.
- The `HashMap` element type is taken from the allocator template argument
  (`DefaultAllocator<std::pair<K, V>>`), with `HashMap<…>::ValueType` and a by-name
  `std::pair<K, V>` lookup as fallbacks.
- The concurrent containers sit on private base classes (`StripedHashTable`,
  `SharedGuarded`); their fields are found through the base classes.
- Needs a build with debug symbols.
