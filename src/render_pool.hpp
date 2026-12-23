#pragma once

// A small set of helper threads that stay alive between pictures, so a node that draws in bands (Shapes) does not
// start and join several threads every frame.
//
// parallelChunks(count, fn) calls fn(c) once for every c in [0, count), spread over the calling thread and the helpers.
// The calling thread always takes part and takes chunks until none are left, so the work gets done even if no helper
// wakes in time. If another thread is already using the helpers, the caller does every chunk itself. Which thread draws
// which chunk never matters to a caller whose chunks write separate memory, so the result equals a plain loop.
// parallelChunks returns only when every chunk has finished and no helper still holds fn.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#ifdef __APPLE__
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace render_pool {

inline void cpuPause() {
#if defined(__aarch64__) || defined(__arm64__)
	asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64)
	asm volatile("pause" ::: "memory");
#else
	std::this_thread::yield();
#endif
}

// A non-owning reference to a callable taking an int. Unlike std::function it never allocates, which matters because
// pictures are drawn every frame. The callable must outlive the call that receives the reference.
class ChunkFn {
public:
	template <typename F>
	ChunkFn(const F& f) : obj(&f), call([](const void* o, int c) { (*static_cast<const F*>(o))(c); }) {}
	void operator()(int c) const {
		call(obj, c);
	}

private:
	const void* obj;
	void (*call)(const void*, int);
};

class Pool {
public:
	explicit Pool(int helpers) {
		for (int i = 0; i < helpers; ++i) {
			threads.emplace_back([this] { helperMain(); });
		}
	}
	~Pool() {
		{
			std::lock_guard<std::mutex> lock(m);
			quit.store(true, std::memory_order_release);
		}
		wake.notify_all();
		for (std::thread& t : threads) {
			t.join();
		}
	}
	Pool(const Pool&) = delete;
	Pool& operator=(const Pool&) = delete;

	int helperCount() const {
		return static_cast<int>(threads.size());
	}

	void run(int count, ChunkFn fn) {
		std::unique_lock<std::mutex> job(jobMutex, std::try_to_lock);
		if (!job.owns_lock() || threads.empty() || count < 2) {
			for (int c = 0; c < count; ++c) {
				fn(c);
			}
			return;
		}
		std::atomic<int> next{0};
		current = &fn;
		nextChunk = &next;
		chunkCount = count;
		generation.fetch_add(1, std::memory_order_release);
		active.store(true, std::memory_order_seq_cst);
		if (sleeping.load(std::memory_order_seq_cst) > 0) {
			{
				std::lock_guard<std::mutex> lock(m);
			}
			wake.notify_all();
		}
		takeChunks(fn, next, count);
		active.store(false, std::memory_order_seq_cst);
		int spins = 0;
		while (helpersInside.load(std::memory_order_seq_cst) > 0) {
			if (spins < 256) {
				++spins;
				cpuPause();
			}
			else {
				std::this_thread::yield();
			}
		}
		current = nullptr;
		nextChunk = nullptr;
	}

private:
	static void takeChunks(ChunkFn fn, std::atomic<int>& next, int count) {
		for (int c = next.fetch_add(1, std::memory_order_relaxed); c < count; c = next.fetch_add(1, std::memory_order_relaxed)) {
			fn(c);
		}
	}

	void helperMain() {
#ifdef __APPLE__
		pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
#endif
		uint64_t seen = 0;
		for (;;) {
			// Stay warm briefly between back-to-back nodes in a render pass so consecutive parallel
			// dispatches avoid kernel sleep/wake overhead (~50-150 us per barrier).
			bool ready = false;
			for (int spin = 0; spin < 4096; ++spin) {
				if (quit.load(std::memory_order_acquire)) {
					return;
				}
				if (active.load(std::memory_order_acquire) && generation.load(std::memory_order_acquire) != seen) {
					ready = true;
					break;
				}
				cpuPause();
			}
			if (!ready) {
				sleeping.fetch_add(1, std::memory_order_seq_cst);
				{
					std::unique_lock<std::mutex> lock(m);
					wake.wait(lock, [this, seen] {
						return quit.load(std::memory_order_acquire) ||
							(active.load(std::memory_order_acquire) && generation.load(std::memory_order_acquire) != seen);
					});
				}
				sleeping.fetch_sub(1, std::memory_order_relaxed);
				if (quit.load(std::memory_order_acquire)) {
					return;
				}
			}
			helpersInside.fetch_add(1, std::memory_order_seq_cst);
			const bool isActive = active.load(std::memory_order_seq_cst);
			const uint64_t g = generation.load(std::memory_order_acquire);
			if (!isActive || g == seen) {
				helpersInside.fetch_sub(1, std::memory_order_release);
				continue;
			}
			seen = g;
			const ChunkFn* fn = current;
			std::atomic<int>* next = nextChunk;
			const int count = chunkCount;
			takeChunks(*fn, *next, count);
			helpersInside.fetch_sub(1, std::memory_order_release);
		}
	}

	std::mutex m;
	std::mutex jobMutex;
	std::condition_variable wake;
	std::vector<std::thread> threads;
	const ChunkFn* current = nullptr;
	std::atomic<int>* nextChunk = nullptr;
	int chunkCount = 0;
	alignas(64) std::atomic<uint64_t> generation{0};
	alignas(64) std::atomic<bool> active{false};
	alignas(64) std::atomic<int> helpersInside{0};
	alignas(64) std::atomic<int> sleeping{0};
	std::atomic<bool> quit{false};
};

// How many threads a picture is spread over, counting the caller: the hardware threads, at most 8. A machine with 16
// or more gets 12: measured on an 18-core machine, 12 threads drew a heavy 1440 x 1080 patch about a fifth faster
// than 8, and 16 no faster than 12. The pictures do not depend on the number (each piece writes its own memory).
inline int threadBudget() {
	static const int budget = [] {
		const int hardware = static_cast<int>(std::thread::hardware_concurrency());
		return hardware >= 16 ? 12 : std::clamp(hardware, 1, 8);
	}();
	return budget;
}

// One pool for the process: threadBudget() threads, counting the caller.
inline Pool& shared() {
	static Pool pool(threadBudget() - 1);
	return pool;
}

template <typename F>
inline void parallelChunks(int count, const F& fn) {
	const ChunkFn ref(fn);
	shared().run(count, ref);
}

// Calls fn(begin, end) over [0, count) in fixed pieces of `piece` items (a multiple of the caller's alignment), run on the
// pool. The pieces do not depend on the thread count, so what each item receives never changes. Small jobs run in one go.
template <typename F>
inline void parallelSpan(size_t count, size_t piece, const F& fn) {
	if (piece == 0 || count <= piece * 2) {
		fn(0, count);
		return;
	}
	const int chunks = static_cast<int>((count + piece - 1) / piece);
	parallelChunks(chunks, [&](int c) {
		const size_t begin = static_cast<size_t>(c) * piece;
		fn(begin, std::min(count, begin + piece));
	});
}

}  // namespace render_pool
