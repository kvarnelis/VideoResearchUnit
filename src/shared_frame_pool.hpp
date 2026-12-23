#pragma once

#include "render_pool.hpp"

#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace shared_frame_pool {

// Copies bytes or floats in parallel when the buffer is large enough to saturate memory bandwidth across cores.
template <typename T>
inline void copyVector(const std::vector<T>& src, std::vector<T>& dst) {
	const size_t n = src.size();
	constexpr size_t kMinParallelBytes = 1u << 20;  // 1 MiB
	if (n == 0) {
		dst.clear();
		return;
	}
	if (dst.size() != n) {
		dst.resize(n);
	}
	if (n * sizeof(T) >= kMinParallelBytes) {
		T* out = dst.data();
		const T* in = src.data();
		const size_t piece = (kMinParallelBytes / 4u) / sizeof(T);
		render_pool::parallelSpan(n, piece, [out, in](size_t begin, size_t end) {
			std::memcpy(out + begin, in + begin, (end - begin) * sizeof(T));
		});
	}
	else {
		std::memcpy(dst.data(), src.data(), n * sizeof(T));
	}
}

template <typename T>
inline void copyFromRaw(const T* src, size_t n, std::vector<T>& dst) {
	constexpr size_t kMinParallelBytes = 1u << 20;  // 1 MiB
	if (n == 0) {
		dst.clear();
		return;
	}
	if (dst.size() != n) {
		dst.resize(n);
	}
	if (n * sizeof(T) >= kMinParallelBytes) {
		T* out = dst.data();
		const size_t piece = (kMinParallelBytes / 4u) / sizeof(T);
		render_pool::parallelSpan(n, piece, [out, src](size_t begin, size_t end) {
			std::memcpy(out + begin, src + begin, (end - begin) * sizeof(T));
		});
	}
	else {
		std::memcpy(dst.data(), src, n * sizeof(T));
	}
}

// A small mutex-backed free-list of recycled frame objects returned via shared_ptr custom deleters.
// The deleter holds a shared_ptr to the pool itself, so handed-out frames safely outlive static teardown.
template <typename T>
class Pool {
public:
	explicit Pool(size_t maxFree = 4) : maxFree_(maxFree) {}
	~Pool() {
		for (T* item : free_) {
			delete item;
		}
	}
	Pool(const Pool&) = delete;
	Pool& operator=(const Pool&) = delete;

	static std::shared_ptr<T> acquire(const std::shared_ptr<Pool<T>>& pool) {
		T* raw = pool->take();
		return std::shared_ptr<T>(raw, [pool](T* item) { pool->give(item); });
	}

private:
	T* take() {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!free_.empty()) {
			T* item = free_.back();
			free_.pop_back();
			return item;
		}
		return new T();
	}

	void give(T* item) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (free_.size() < maxFree_) {
				free_.push_back(item);
				return;
			}
		}
		delete item;
	}

	std::mutex mutex_;
	std::vector<T*> free_;
	size_t maxFree_;
};

}  // namespace shared_frame_pool
