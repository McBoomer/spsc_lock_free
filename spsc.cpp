// single producer / single consumer ring buffer + a quick benchmark

// for the benchmark / results dump
#include <cmath>
#include <fstream>
#include <vector>

#include <cstring>
#include <ctime>
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif

#include <algorithm>
#include <atomic>
#include <new>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <chrono>
#include <bit>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif
#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif



namespace spsc {

	inline constexpr std::size_t kCacheLine = 128; // 128 padding constatn that prevents false sharing

	template <typename T> concept ZeroCopyable = std::is_trivially_copyable_v<T>
		&& std::is_trivially_default_constructible_v<T>
		&& std::is_trivially_destructible_v<T>;

	template <typename T>
		class alignas(kCacheLine) Fifo {

			static_assert(std::atomic<std::size_t>::is_always_lock_free,
					"need lock-free size_t atomics for this to make sense");
			static constexpr std::size_t kAlign = std::max(kCacheLine, alignof(T));

			T* const ring_;
			std::size_t const mask_;

			// producer side. cached copy of the other cursor so we dont hit the shared line every time
			alignas(kCacheLine) std::atomic<std::size_t> pushCursor_{0};
			alignas(kCacheLine) std::size_t cachedPopCursor_{0};

			// consumer side, same idea
			alignas(kCacheLine) std::atomic<std::size_t> popCursor_{0};
			alignas(kCacheLine) std::size_t cachedPushCursor_{0};

			T* slot(std::size_t cursor) const noexcept { return ring_ + (cursor & mask_); }

			static T* allocate(std::size_t capa) {
				std::size_t const bytes = (capa * sizeof(T) + kCacheLine - 1) / kCacheLine * kCacheLine;
				return static_cast<T*>(::operator new(bytes, std::align_val_t(kAlign)));
			}

			// only reload the real cursor when the cached one says we dont have room
			std::size_t free_slots(std::size_t pushCursor, std::size_t wanted) noexcept {
				if (capa() - (pushCursor - cachedPopCursor_) < wanted)
					cachedPopCursor_ = popCursor_.load(std::memory_order_acquire);
				return capa() - (pushCursor - cachedPopCursor_);
			}

			std::size_t ready_slots(std::size_t popCursor, std::size_t wanted) noexcept {
				if (cachedPushCursor_ - popCursor < wanted) {
					cachedPushCursor_ = pushCursor_.load(std::memory_order_acquire);
				}
				return cachedPushCursor_ - popCursor;
				}

		public:
			// capacity gets rounded up to a power of 2 so we can mask instead of mod
			explicit Fifo(std::size_t capa) : ring_{allocate(std::bit_ceil(capa))},
				 mask_{std::bit_ceil(capa) - 1} {}

			Fifo(Fifo const&) = delete;

			~Fifo() {
				if constexpr (!std::is_trivially_destructible_v<T>)
					for (auto c = popCursor_.load(std::memory_order_relaxed); c != pushCursor_.load(std::memory_order_relaxed); ++c)
						std::destroy_at(slot(c));
				::operator delete(ring_, std::align_val_t{kAlign});
		}

			std::size_t capa() const noexcept { return mask_ + 1; }

			std::size_t size() const noexcept {
				auto const pop = popCursor_.load(std::memory_order_acquire);
				auto const push = pushCursor_.load(std::memory_order_acquire);
				return std::min(push - pop, capa());
			}

			bool empty() const noexcept { return size() == 0; }
			bool full() const noexcept { return size() == capa(); }


			template <typename... Args>
				[[nodiscard]] bool try_emplace(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
					auto const pushCursor = pushCursor_.load(std::memory_order_relaxed);
					if (free_slots(pushCursor, 1) == 0) return false;
					std::construct_at(slot(pushCursor), std::forward<Args>(args)...);
					pushCursor_.store(pushCursor + 1, std::memory_order_release);
					return true;
				}

			[[nodiscard]] bool try_push(T const& value) { return try_emplace(value); }
			[[nodiscard]] bool try_push(T&& value) { return try_emplace(std::move(value)); }

			[[nodiscard]] std::size_t try_push_n(T const* src, std::size_t n) requires std::is_nothrow_copy_constructible_v<T> {
				auto const pushCursor = pushCursor_.load(std::memory_order_relaxed);
				n = std::min(n, free_slots(pushCursor, n));
				if (n == 0) return 0;
				auto const first = std::min(n, capa() - (pushCursor & mask_));
				std::uninitialized_copy_n(src, first, slot(pushCursor));
				std::uninitialized_copy_n(src + first, n - first, ring_);
				pushCursor_.store(pushCursor + n, std::memory_order_release);
				return n;
			}

			[[nodiscard]] bool try_pop(T& out) noexcept(std::is_nothrow_move_assignable_v<T>) {
				auto const popCursor = popCursor_.load(std::memory_order_relaxed);
				if (ready_slots(popCursor, 1) == 0) return false;
				T* const element = slot(popCursor);
				out = std::move(*element);
				std::destroy_at(element);
				popCursor_.store(popCursor + 1, std::memory_order_release);
				return true;
			}

			[[nodiscard]] std::size_t try_pop_n(T* dst, std::size_t n) requires std::is_nothrow_move_assignable_v<T> {
				auto const popCursor = popCursor_.load(std::memory_order_relaxed);
				n = std::min(n, ready_slots(popCursor, n));
				if (n == 0) return 0;
				auto const first = std::min(n, capa() - (popCursor & mask_));
				std::move(slot(popCursor), slot(popCursor) + first,dst);
				std::move(ring_, ring_ + (n - first), dst + first);
				std::destroy_n(slot(popCursor), first);
				std::destroy_n(ring_, n - first);
				popCursor_.store(popCursor + n, std::memory_order_release);
				return n;
			}


			// lets you write straight into / read straight out of the slot, cursor moves when it goes out of scope
			template <bool IsPush>
				class Handle {
					Fifo* fifo_ = nullptr;
					std::size_t cursor_ = 0;

				public:
					Handle() = default;
					explicit Handle(Fifo* fifo, std::size_t cursor) noexcept : fifo_{fifo}, cursor_{cursor} {}
					Handle(Handle&& other) noexcept : fifo_{std::exchange(other.fifo_, nullptr)}, cursor_{other.cursor_} {}

					~Handle() {
						if (fifo_) {
							(IsPush
								? fifo_->pushCursor_
								: fifo_->popCursor_
							).store(cursor_ + 1, std::memory_order_release);
						}
					}

						explicit operator bool() const noexcept { return fifo_ != nullptr; }
						void release() noexcept { fifo_ = nullptr; }
						T* get() const noexcept { return fifo_->slot(cursor_); }
						T& operator*() const noexcept { return *get(); }
						T* operator->() const noexcept { return get(); }

					};

					using Pusher = Handle<true>;
					using Popper = Handle<false>;

					[[nodiscard]] Pusher push() noexcept requires ZeroCopyable<T> {
						auto const pushCursor = pushCursor_.load(std::memory_order_relaxed);
						return free_slots(pushCursor, 1) ? Pusher{this, pushCursor} : Pusher{};
					}
					[[nodiscard]] Popper pop() noexcept requires ZeroCopyable<T> {
						auto const popCursor = popCursor_.load(std::memory_order_relaxed);
						return ready_slots(popCursor, 1) ? Popper{this, popCursor} : Popper{};
					}
				};

			inline void cpu_relax() noexcept {
				#if defined (__x86_64__) || defined(_M_X64)
					_mm_pause();
				#elif defined(__aarch64__)
					asm volatile("yield");
				#endif
			}

			inline void pin_to_cpu(int cpu) {
				#if defined(__linux__)
					cpu_set_t set;
					CPU_ZERO(&set);
					CPU_SET(cpu, &set);
					if (pthread_setaffinity_np(pthread_self(), sizeof(set), &set) != 0)
						std::fprintf(stderr, "warning, could not pin to the cpu %d\n", cpu);
				#elif defined(_WIN32)
					if (SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << cpu) == 0)
						std::fprintf(stderr, "warning, could not pin to the cpu %d\n", cpu);
				#else
					(void)cpu;
				#endif
			}

			inline void require(bool ok, char const* what) {
				if (!ok) {
					std::fprintf(stderr, "FAILURE: %s\n", what);
					std::abort();
				}
			}
			// quick sanity checks, run before every benchmark
			void self_test() {
				spsc::Fifo<std::string> q(3);
				require(q.capa() == 4 && q.empty() && q.size() == 0, "fresh queue should be empty");
				std::string s;
				for (int lap = 0; lap < 5; ++lap) {
					for (int i = 0; i < 4; ++i) require(q.try_emplace(40, char('a' + i)), "emplace failed");
					require(q.full() && !q.try_push(std::string("x")), "push should fail when full");
					for (int i = 0; i < 4; ++i) require(q.try_pop(s) && s == std::string(40, char('a' + i)), "popped out of order");
					require(q.empty() && !q.try_pop(s), "pop should fail when empty");
				}

			require(q.try_push(std::string(64, 'z')), "leftover strings (dtor should clean these up)");

			spsc::Fifo<int> z(8);
			{ auto p = z.push(); require(bool(p), "pusher"); *p = 42; }
			{ auto p = z.pop(); require(p && *p == 42, "popper"); }
			{ auto p = z.pop(); require(!p, "popper on empty"); }
			{ auto p = z.push(); *p = 7; p.release(); }
			require(z.empty(), "release() should drop the write");
			int in[6] = {1, 2, 3, 4, 5, 6}, out[6] = {};
			for (int lap = 0; lap < 3; lap++) {
				require(z.try_push_n(in, 6) == 6 && z.try_push_n(in, 6) == 2, "bulk push, partial when almost full");
				require(z.try_pop_n(out, 6) == 6 && std::equal(in, in + 6, out), "bulk pop in order");
				require(z.try_pop_n(out, 6) == 2 && out[0] == 1 && out[1] == 2, "bulk pop drains rest");
			}

		}

			using Value = std::int64_t;
			using Clock = std::chrono::steady_clock;

			template <typename Produce, typename Consume>
				double ops_per_sec(int consumerCpu, int producerCpu, Value items, Produce produce, Consume consume) {
					std::thread consumer([&] { pin_to_cpu(consumerCpu); consume(); });
					pin_to_cpu(producerCpu);
					auto const start = Clock::now();
					produce();
					consumer.join();
					std::chrono::duration<double> const seconds = Clock::now() - start;
					return double(items) / seconds.count();

				}

				inline constexpr char const* kBuildFlags = "-std=c++20 -O3 -march=native -DNDEBUG";
				inline constexpr char const* kNotes = "laptop plugged in, best performance power mode";

				std::string cpu_name() {
				#if defined(_MSC_VER) || defined(__x86_64__) || defined(__i386__)
					char brand[49] = {};
					for (unsigned i = 0; i < 3; ++i) {
						unsigned regs[4] = {};
				#if defined(_MSC_VER)
						__cpuid(reinterpret_cast<int*>(regs), int(0x80000002u + i));
				#else
						__get_cpuid(0x80000002u + i, &regs[0], &regs[1], &regs[2], &regs[3]);
				#endif
						std::memcpy(brand + 16 * i, regs, 16);
					}
					std::string s = brand;
					s.erase(0, s.find_first_not_of(' '));
					return s;
				#else
					return "unknown";
				#endif
				}

				std::string compiler_name() {
				#if defined(__clang__)
					return std::string("clang ") + __clang_version__;
				#elif defined(__GNUC__)
					return std::string("g++ ") + __VERSION__;
				#elif defined(_MSC_VER)
					return "MSVC " + std::to_string(_MSC_VER);
				#else
					return "unknown";
				#endif
				}

				char const* os_name() {
				#if defined(_WIN32)
					return "Windows";
				#elif defined(__linux__)
					return "Linux";
				#else
					return "unknown";
				#endif
				}

			int main(int argc, char** argv) {
				int const consumerCpu = argc > 1 ? std::atoi(argv[1]) : 0;
				int const producerCpu = argc > 2 ? std::atoi(argv[2]) : 1;
				Value const n = argc > 3 ? std::atoll(argv[3]) : 100'000'000;
				self_test();
				std::puts("SELF TEST: PASS");

				spsc::Fifo<Value> q(1 << 17);
				constexpr std::size_t kBatch = 256;
				auto const check = [](Value got, Value want) { require(got == want, "value out of order"); };

				auto single = [&] {
					return ops_per_sec(consumerCpu, producerCpu, n,
							[&] { for (Value i = 0; i < n; ++i) while (!q.try_push(i)) cpu_relax(); },
							[&] { Value v; for (Value i = 0; i < n; ++i) { while (!q.try_pop(v)) cpu_relax(); check(v, i); }});
				};

				auto proxy = [&] {
					return ops_per_sec(consumerCpu, producerCpu, n,
							[&] { for (Value i = 0; i < n; ++i) for (;;) { if (auto p = q.push()) { *p = i; break; } cpu_relax(); }},
							[&] { for (Value i = 0; i < n; ++i) for (;;) { if (auto p = q.pop()) {check(*p, i); break; } cpu_relax(); }});
				};

				auto bulk = [&] {
					return ops_per_sec(consumerCpu, producerCpu, n, [&] {
						Value buf[kBatch];
						for (Value next = 0; next < n; next += Value(kBatch)) {
							auto const want = std::size_t(std::min<Value>(kBatch, n - next));
							for (std::size_t k = 0; k < want; ++k) buf[k] = next + Value(k);
							for (std::size_t done = 0; done < want;) {
								std::size_t const pushed = q.try_push_n(buf + done, want - done);
								if (pushed == 0) cpu_relax();
								done += pushed;
							}
						}
					},
					[&] {
						Value buf[kBatch];
						for (Value expected = 0; expected < n;) {
						std::size_t const got = q.try_pop_n(buf, kBatch);
						if (got == 0) cpu_relax();
						for (std::size_t k = 0; k < got; ++k) check(buf[k], expected++);
						}
					});
				};

			    char const* const names[3] = {"single", "proxy", "bulk"};
			    constexpr int kRuns = 10;
				std::vector<double> results[3];

				std::ofstream csv("results.csv");
				if (!csv) {
					std::fprintf(stderr, "error: can't open results.csv\n");
					return 1;
				}
				csv << "run,mode,ops_per_sec\n";

					std::time_t const now = std::time(nullptr);
					char stamp[32];
					std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", std::localtime(&now));

					char setup[1024];
					std::snprintf(setup, sizeof setup,
						"# date: %s\n"
						"# cpu: %s (%u logical cpus)\n"
						"# os: %s\n"
						"# compiler: %s\n"
						"# flags: %s\n"
						"# pinned: consumer=cpu%d producer=cpu%d\n"
						"# capacity: %zu slots, items/run: %lld, batch: %zu, runs: %d\n"
						"# notes: %s\n",
						stamp, cpu_name().c_str(), std::thread::hardware_concurrency(), os_name(), compiler_name().c_str(),
						kBuildFlags, consumerCpu, producerCpu, q.capa(), static_cast<long long>(n), kBatch, kRuns, kNotes);
					std::fputs(setup, stdout);
					csv << setup;

				std::printf("%-6s %12s %12s %12s   (millions of items/s)\n", "run", "single", "proxy", "bulk");
				for (int run = 1; run <= kRuns; ++run) {
					double const r[3] = {single(), proxy(), bulk()};
					std::printf("%-6d %12.1f %12.1f %12.1f\n", run, r[0] / 1e6, r[1] / 1e6, r[2] / 1e6);
					for (int m = 0; m < 3; ++m) {
					results[m].push_back(r[m]);
					csv << run << ',' << names[m] << ',' << std::llround(r[m]) << '\n';
					}
				}

				double median[3], best[3];
				for (int m = 0; m < 3; ++m) {
					std::sort(results[m].begin(), results[m].end());
					median[m] = (results[m][kRuns / 2 - 1] + results[m][kRuns / 2]) / 2;
					best[m] = results[m].back();
				}

				std::printf("%-6s %12.1f %12.1f %12.1f\n", "median", median[0] / 1e6, median[1] / 1e6, median[2] / 1e6);
				std::printf("%-6s %12.1f %12.1f %12.1f\n", "best", best[0] / 1e6, best[1] / 1e6, best[2] / 1e6);
				std::puts("saved results.csv");
				
				return 0;

				}

}

int main(int argc, char** argv) { return spsc::main(argc, argv); }
