# spsc-fifo

this is a single-file, dependency-free c++20 lock-free queue for one producer and one consumer. on my laptop it moves **103m items/sec** one at a time, and **3.39g items/sec** when items are sent in groups of 256.

i built it while working through charles frasch's cppcon 2023 talk, [*spsc lock-free, wait-free fifo from the ground up*](https://github.com/CharlesFrasch/cppcon2023). after reaching his final version, i kept going and added:

- a bitmask locks the capacity to a power of two and uses bitwise AND - 1 operation to replace the % operator, one of the slowest arithmetic operators in c++
- 128-byte padding, so the two threads never fight over a cache line solving false  sharing
- bulk push and pop, which send one signal per group of items instead of one per item (this is where the 33x jump comes from)
- try_emplace with strong exception safety
- zero-copy pusher and popper handles that write straight into the ring

i checked it with threadsanitizer, addresssanitizer and ubsan, and they found no races, leaks or undefined behaviour. my favourite check: switching the publishing store to relaxed made threadsanitizer report a race straight away, which shows the memory ordering is doing real work.

**i documented 30 runs, design decisions, what went wrong and my raw notes, it's on my site:** [muadhkhan.dev/writing/spsc-fifo](https://www.muadhkhan.dev/writing/spsc-fifo/)

## results

![Alt text](docs/img/throughput.png)

| mode | signals per item | median throughput (millions of items/sec) | min - max |
| --- | --- | ---: | ---: |
| bulk | 1 per group of up to 256 | **3,386.5** | 3,019.8 - 3,571.4 |
| single | 1 | **103.2** | 98.0 - 140.1 |
| proxy | 1, in place | **86.5** | 85.4 - 87.1 |

charles frasch achieved a peak throughput of ~165 million operations per second during his talk where my additions generated around 3.39 billion operations a second

![Alt text](docs/img/run-1.png)

*amd ryzen 7 4700u, windows 11, g++ 15.2.0 with -std=c++20 -O3 -march=native -DNDEBUG. consumer pinned to cpu 0, producer to cpu 2. 131,072 int64_t slots, 100m items per run, 10 runs per mode.*

## try it yourself

compile it in release mode and pass in the two cores you want to use (consumer first, then producer):

g++ -std=c++20 -O3 -march=native -DNDEBUG -pthread spsc.cpp -o spsc

./spsc 0 2

for steadier numbers, plug your laptop in and pick two physical cores, not hyper-threaded siblings.

---

made by [muadh khan](https://github.com/McBoomer) in markham, based on [charles frasch's cppcon 2023 talk]([https://github.com/CharlesFrasch/cppcon2023](https://www.youtube.com/watch?v=K3P_Lmq6pw0&t)). feedback and issues are always welcome.
