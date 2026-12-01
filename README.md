(had to wipe and recommit everything)
<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/banner-dark.svg">
  <img src="docs/img/banner-light.svg" alt="spsc lock-free, wait-free c++20 fifo: 103M items/sec, and 3.39G items/sec in groups of 256" width="880">
</picture>

<br>

[**Results**](#results) &nbsp;·&nbsp; [**Quickstart**](#quickstart) &nbsp;·&nbsp; [**Design**](#design) &nbsp;·&nbsp; [**Background**](#background) &nbsp;·&nbsp; [**Validation**](#validation)

<sub>c++20, single file, no dependencies; tested with ThreadSanitizer, ASan and UBSan.</sub>

</div>

<br>

> **cleaner documentation and raw notes:** [muadhkhan.dev/writing/spsc-fifo](https://www.muadhkhan.dev/writing/spsc-fifo/)

A single producer/consumer c++20 lock-free queue which can transfer **103M items/sec**, and **3.39G items/sec** in groups
of 256. It is bound to two cores on an AMD Ryzen 7 4700U.

Developed from the CppCon 2023 talk [*'SPSC Lock-free, Wait-free Fifo from the Ground Up'*](https://github.com/CharlesFrasch/cppcon2023)
by Charles Frasch. Further development beyond the final version (fifo5) included:

- Power-of-two capacity, therefore `cursor & mask_` rather than `cursor % capacity`.
- 128-byte padding for all hot variables, the fifo class and the ring, to ensure the two threads never share a cache line.
- Bulk `try_push_n` and `try_pop_n`, requiring a single signal between threads per group of items, not per item.
- `try_emplace` with strong exception safety. `[[nodiscard]]` was added to all functions where the result is important.
- Zero-copy `Pusher` and `Popper` classes to allow in-place insertion and extraction.
- Benchmarking: pinned threads, a spin-wait hint, three benchmarking modes, a csv detailing the machine and a python graph.

| Filename | Description |
| --- | --- |
| `spsc.cpp` | Fifo, self-validation and benchmark. |
| `plot_results.py` | Graphs `throughput.png` from all `results_*.csv` files. |
| `results_*.csv` | Benchmark results. The first lines of each file are a `#` header describing the machine. |

## Results

| Mode | Signals per item | Median throughput (millions items/sec) | Min - Max |
| --- | --- | ---: | ---: |
| Bulk | 1 per group of up to 256 | **3,386.5** | 3,019.8 - 3,571.4 |
| Single | 1 | **103.2** | 98.0 - 140.1 |
| Proxy | 1, in place | **86.5** | 85.4 - 87.1 |

<sub>AMD Ryzen 7 4700U (8 cores), Windows 11. Compiled using g++ 15.2.0 (MSYS2 UCRT64). Compiler flags:
`-std=c++20 -O3 -march=native -DNDEBUG`. Consumer thread on CPU 0, producer thread on CPU 2. The fifo has 131,072
`int64_t` slots. 100M items were pushed per benchmark run, and 10 runs were carried out for each mode.</sub>

<p align="center"><img src="docs/img/throughput.png" alt="median throughput for single, proxy and bulk modes on a logarithmic scale, three launches" width="760"></p>

<p align="center"><sub>Median throughput for single, proxy and bulk modes (logarithmic scale). Three consecutive launches are
closely comparable, differing by just a few percent. Although the legend refers to core pairs, all three launches used
CPUs 0 and 2; the plotting script labelled them before it could read the header data.</sub></p>

- Bulk throughput is roughly 33x greater than single. Rather than the 8 bytes needing to be copied, the costly part is the
  cache line containing the cursor, which must shuttle between the two cores. For each 256-item group, one signal is sent.
  Around 27 GB/s is transferred between the cores at 3.39G items/sec. As the consumer inspects every item, nothing is missed.
- Single throughput is lower than in the talk (691M/sec on an i7-9700). Single is restricted by the speed at which a cache
  line can be transferred between the selected core pair. Other core pairs may perform better.
- Proxy throughput is marginally slower than single for 8-byte `int64_t`. However, proxy's real advantage, avoiding copies
  of large structs, has yet to be investigated.

<details>
<summary>Terminal output from one benchmark launch</summary>
<p><img src="docs/img/run-1.png" alt="terminal output from one benchmark launch" width="560"></p>
</details>

## Quickstart

**Windows (MinGW g++ from MSYS2)**

```powershell
g++ -std=c++20 -O3 -march=native -DNDEBUG spsc.cpp -o spsc.exe
.\spsc.exe 0 2              # consumer and producer cores
.\spsc.exe 0 2 1000000      # optional number of items: a fast 1M-item test
```

Note: for MSVC, compile with `cl /std:c++20 /O2 /EHsc /DNDEBUG spsc.cpp`. Always compile in release mode, never in debug.

**Linux / WSL2**

```bash
g++ -std=c++20 -O3 -march=native -DNDEBUG -pthread spsc.cpp -o spsc
./spsc 0 2

# thread and memory validation (20-50x slower, so reduce the number of items)
g++ -std=c++20 -O1 -g -fsanitize=thread -pthread spsc.cpp -o spsc_tsan && ./spsc_tsan 0 2 300000
g++ -std=c++20 -O1 -g -fsanitize=address,undefined -pthread spsc.cpp -o spsc_asan && ./spsc_asan 0 2 2000000
```

**Plotting**

```bash
python -m pip install pandas matplotlib
python plot_results.py
```

For consistent results, plug in the laptop. In Windows, set the power mode to 'best performance'. Close demanding
applications. Select two physical cores (`lscpu -e` on Linux, or Coreinfo from Sysinternals on Windows). Hyper-threaded
siblings share an L1 cache, which makes results look better than a real pair of cores would.

## Design

### Ring and cursors

- The ring is circular. `pushCursor_` and `popCursor_` are incremented for every push and pop respectively. They are never reset.
- A cursor identifies its slot with a bitwise AND: `cursor & mask_`. For example, with 16 slots, cursor 35 is slot 3 on lap 2 (its third pass around the ring).
- Items in the queue are given by `push - pop`. 0 indicates an empty queue, and the queue is full when `push - pop` equals the capacity. Because the counters are never reset, empty and full can be told apart even when both cursors point to the same slot.

### Data races and solutions

| Race | Solution |
| --- | --- |
| Producer updates `pushCursor_` whilst consumer reads it. | `std::atomic` |
| Consumer updates `popCursor_` whilst producer reads it. | `std::atomic` |
| Producer updates a slot whilst consumer reads it. | `pushCursor_.store(release)` and `pushCursor_.load(acquire)` |
| Producer updates a slot in the next lap, potentially whilst the consumer is still reading it. | `popCursor_.store(release)` and `popCursor_.load(acquire)` |

| Order | Guarantee | Application | x86 cost |
| --- | --- | --- | --- |
| `seq_cst` | Global order for all `seq_cst` operations. | Not used. | `XCHG` (full fence) |
| `release` | Reads and writes before the store cannot be moved after it. | Publishing a cursor. | `MOV` |
| `acquire` | Reads and writes after the load cannot be moved before it. | Reading another thread's cursor. | `MOV` |
| `relaxed` | Atomic, but no ordering. | Reading one's own cursor. | `MOV` |

If an acquire load reads the value written by a release store, then everything the releasing thread did before the store
is visible to the acquiring thread. Since only one thread ever updates each cursor, a read-modify-write (`LOCK XADD`) is
never required. Should the atomics be implemented using a hidden lock, the build fails due to
`static_assert(std::atomic<std::size_t>::is_always_lock_free)`.

### Memory layout: no false sharing

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/img/layout-dark.svg">
    <img src="docs/img/layout-light.svg" alt="each thread only modifies its own 128-byte memory lines; only the cursors cross between cores" width="800">
  </picture>
</p>

Each thread only modifies its own 128-byte memory lines. Only the two cursors cross between cores.

Cores cache memory in 64-byte lines. Writing to any byte in a line invalidates that line on all other cores. If the
cursors were on the same line, each push would knock the line out of the consumer's cache and each pop would knock it out
of the producer's. `alignas(kCacheLine)` ensures each hot variable begins on its own 128-byte boundary (Intel's L2
prefetcher fetches lines in pairs, and Apple M-series cores have 128-byte lines). The class is also aligned, so it is 640
bytes in size and nothing external can share its memory lines.

### Cached cursors

As the producer only needs the actual `popCursor_` when the queue appears to be full, it keeps a private
`cachedPopCursor_`. The real `popCursor_` is re-read only when the cached copy suggests there is no more space. Likewise,
the consumer keeps a private `cachedPushCursor_`. As a stale cached cursor can never over-estimate the available space,
it is always safe. Typically, neither thread accesses the other's cache line.

### Bulk push/pop

Items are transferred in up to two linear sections (the ring is stored flat in memory), and a single release store
signals the update. With 16 slots, if the push cursor is on slot 13 and 6 items are to be added, then items 0-2 go to
slots 13-15 and items 3-5 to slots 0-2. `pushCursor_` is then increased by 6. For `int64_t`, each section compiles to one
`memmove`.

### Zero-copy handles

```cpp
{
    auto p = q.push();      // reserve next slot
    if (p) {
        p->price = 100;     // write straight into the ring
        p->qty = 5;
    }
}                           // ~Handle: pushCursor_ + 1, consumer can now access this
```

`Handle` is a class which can act as either a `Pusher` or a `Popper`. Its destructor performs a release store to
finalise the slot, and `release()` cancels a handle. As handles are move-only, a slot is never finalised twice. Handles
can only be formed for types which are trivially copyable, default-constructible and destructible (the `ZeroCopyable`
concept). `try_push` and `try_pop` can be used for any type.

## Background

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/img/evolution-dark.svg">
    <img src="docs/img/evolution-light.svg" alt="replacing % with a bitmask increased the talk's best queue from 165M to 691M operations per second" width="800">
  </picture>
</p>

<p align="center"><sub>Replacing % with a bitmask increased the best-performing queue in the talk from 165M to 691M operations
per second. Median operations per second on an i7-9700 with 131,072 <code>int64_t</code> slots, from Charles Frasch's CppCon 2023 slides.</sub></p>

1. **fifo1**: ring with the `%` operator. Four data races. Worked in a debug build, but crashed when built with `-O2`.
2. **fifo2**: atomic cursors with default `seq_cst` ordering. Correct, but fenced, and both cursors were on the same cache line.
3. **fifo3**: release, acquire and relaxed ordering, plus `alignas` padding. Around 3.3x faster than fifo2.
4. **fifo4**: cached cursors. Typically neither thread accesses the other's cache line.
5. **fifo4a**: power-of-two capacity and a mask, replacing a slow division with a 1-cycle AND.
6. **fifo5**: zero-copy `Pusher` and `Popper` classes.
7. **This project**: fifo4a's mask, fifo5's classes and 128-byte padding, plus aligned ring storage, `try_emplace` and bulk push/pop.

## Benchmarking

| Mode | Producer | Consumer | Signals per item |
| --- | --- | --- | --- |
| Single | `try_push(i)` | `try_pop(v)` | 1 |
| Proxy | `push()`, then `*p = i` | `pop()`, then read `*p` | 1 |
| Bulk | `try_push_n(buf, 256)` | `try_pop_n(buf, 256)` | 1 per group |

During each benchmark run, 100M `int64_t` items are pushed. The consumer validates that each item is the expected
sequential value. Threads are pinned (`pthread_setaffinity_np` / `SetThreadAffinityMask`), and spin-wait loops call
`cpu_relax()` (`PAUSE` / `YIELD`). Time is measured from when the threads start until they join. Ten runs are carried out
for each mode, and the median throughput is recorded with the minimum and maximum. Output is printed as a table and saved
in `results.csv`, whose header details the machine configuration:

```csv
# cpu: AMD Ryzen 7 4700U with Radeon Graphics (8 logical cpus)
# os: Windows
# compiler: g++ 15.2.0
# flags: -std=c++20 -O3 -march=native -DNDEBUG
# pinned: consumer=cpu0 producer=cpu2
# capacity: 131072 slots, items/run: 100000000, batch: 256, runs: 10
run,mode,ops_per_sec
1,single,102400000
```

## Validation

- Before benchmarking, a self-test runs. It covers capacity rounding; full and empty states; fifo order over multiple laps with heap-allocated `std::string`s; destruction of left-over items; handle commit, null handles and `release()`; and bulk push/pop across the ring boundary.
- **ThreadSanitizer**: no data races were found in any mode. Switching the publishing store to `relaxed` immediately caused it to report a race, so the memory ordering is doing real work.
- **AddressSanitizer and UBSan**: no memory leaks, out-of-bounds memory access or undefined behaviour were found.

## Limitations and future work

- Only one handle should exist per side at a time. Do not interleave handles with `try_push` / `try_pop` while a handle exists.
- `size()`, `empty()` and `full()` are snapshots, which may already be out of date while the threads are running.
- Capacity is rounded up to the nearest power of two (e.g. 1000 becomes 1024).
- Bulk functions need non-throwing copies and/or moves. Handles require `ZeroCopyable` types.
- The benchmark currently measures throughput only. Latency has yet to be analysed.

- [ ] Generate graphs for multiple core pairs.
- [ ] Latency (p50/p99), with the producer throttled to a steady rate and `__rdtsc()` used to timestamp items.
- [ ] A mutex and condition-variable baseline, plus the talk's fifo2-fifo4, in the same benchmarking environment.
- [ ] A 64-byte structure to show where zero-copy handles outperform copying.
- [ ] Native Windows vs WSL2 vs native Linux.
- [ ] Cache misses per item, using AMD uProf or `perf`.

## References

- Charles Frasch, *'SPSC Lock-free, Wait-free Fifo from the Ground Up'*, CppCon 2023 ([code](https://github.com/CharlesFrasch/cppcon2023)). Code for fifo1-fifo5, and the reference for the comparative figures.
- Erik Rigtorp, [SPSCQueue](https://github.com/rigtorp/SPSCQueue).
- Boost.Lockfree, [spsc_queue](https://www.boost.org/doc/libs/1_82_0/boost/lockfree/spsc_queue.hpp).
- [AMD uProf](https://www.amd.com/en/developer/uprof.html).
- Fedor Pikus, *C++ atomics, from basic to advanced*; Timur Doumler, *What is low-latency C++?* (CppNow 2023); Robert Leahy, *Taking a byte out of C++*.

<br>

<div align="center"><sub>Developed by <a href="https://github.com/McBoomer">Muadh Khan</a> in Markham &nbsp;·&nbsp; based on <a href="https://github.com/CharlesFrasch/cppcon2023">Charles Frasch's CppCon 2023 talk</a></sub></div>
