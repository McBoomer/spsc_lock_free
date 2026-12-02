# spsc-fifo

A single-file, dependency-free C++20 lock-free single-producer/single-consumer queue that transfers **103M items/sec** one at a time and **3.39G items/sec** in groups of 256. It builds on Charles Frasch's CppCon 2023 talk [*SPSC Lock-free, Wait-free Fifo from the Ground Up*](https://github.com/CharlesFrasch/cppcon2023) and extends the talk's final version with:

- a power-of-two capacity, so a bitmask replaces `%`
- 128-byte padding, so the two threads never share a cache line
- bulk `try_push_n`/`try_pop_n`, which send one signal per group of items
- `try_emplace` with strong exception safety
- zero-copy `Pusher`/`Popper` handles

ThreadSanitizer, AddressSanitizer and UBSan report no races, leaks or undefined behaviour.

📄 **Full write-up, design notes and raw notes:** [muadhkhan.dev/writing/spsc-fifo](https://www.muadhkhan.dev/writing/spsc-fifo/)

## Results

| Mode | Signals per item | Median throughput (millions of items/sec) | Min – Max |
| --- | --- | ---: | ---: |
| Bulk | 1 per group of up to 256 | **3,386.5** | 3,019.8 – 3,571.4 |
| Single | 1 | **103.2** | 98.0 – 140.1 |
| Proxy | 1, in place | **86.5** | 85.4 – 87.1 |

*AMD Ryzen 7 4700U, Windows 11, g++ 15.2.0 (`-std=c++20 -O3 -march=native -DNDEBUG`). Consumer pinned to CPU 0, producer to CPU 2. 131,072 `int64_t` slots, 100M items per run, 10 runs per mode.*

## Quickstart

```bash
g++ -std=c++20 -O3 -march=native -DNDEBUG -pthread spsc.cpp -o spsc
./spsc 0 2        # consumer core, producer core
```

---

Developed by [Muadh Khan](https://github.com/McBoomer) in Markham, based on [Charles Frasch's CppCon 2023 talk](https://github.com/CharlesFrasch/cppcon2023).
