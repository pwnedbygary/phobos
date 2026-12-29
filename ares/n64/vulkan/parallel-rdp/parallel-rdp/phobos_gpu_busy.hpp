// Deferred-SyncFull GPU/RDRAM hazard tracking: 16-byte line masks grouped into
// generations sealed with the GPU timeline that covers their submitted work.
//
// This header is deliberately self-contained (C++ standard library only) so
// the busy-map ring can be exercised by host unit tests without Granite/ares.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

namespace RDP
{
enum class PhobosBusyMap : uint32_t
{
	WriteRdram = 0,
	ReadRdram = 1,
};

class PhobosGpuBusy
{
public:
	using NotifyFn = void (*)(void *user);

	PhobosGpuBusy() = default;
	PhobosGpuBusy(NotifyFn fn, void *user) : notify_fn(fn), notify_user(user) {}

	void setNotify(NotifyFn fn, void *user = nullptr)
	{
		notify_fn = fn;
		notify_user = user;
	}

	void clear()
	{
		std::lock_guard<std::mutex> holder{lock};
		for (uint32_t i = 0; i < kBankCount; i++)
		{
			banks[i].state.store(kStateFree, std::memory_order_release);
			clearBankBits(banks[i]);
		}
		for (uint32_t w = 0; w < kWords; w++)
		{
			agg_write_rdram[w].store(0, std::memory_order_relaxed);
			agg_read_rdram[w].store(0, std::memory_order_relaxed);
		}
		writer.store(0, std::memory_order_release);
		banks[0].state.store(kStateWriter, std::memory_order_release);
		agg_dirty.store(0, std::memory_order_release);
	}

	void rotateGeneration()
	{
		std::lock_guard<std::mutex> holder{lock};
		uint32_t current = writer.load(std::memory_order_acquire);
		if (current >= kBankCount)
			return;
		Bank &cur = banks[current];
		if (cur.state.load(std::memory_order_acquire) != kStateWriter)
			return;
		if (!cur.used.load(std::memory_order_acquire))
			return;
		uint32_t next = kBankCount;
		for (uint32_t i = 0; i < kBankCount; i++)
		{
			if (i == current)
				continue;
			if (banks[i].state.load(std::memory_order_acquire) == kStateFree)
			{
				next = i;
				break;
			}
		}
		// If every bank is still in flight, keep accumulating in the writer bank.
		// A later seal covers everything once a bank frees up; marks are never
		// dropped early.
		if (next == kBankCount)
			return;
		Bank &nb = banks[next];
		nb.state.store(kStateWriter, std::memory_order_release);
		writer.store(next, std::memory_order_release);
		cur.state.store(kStateClosed, std::memory_order_release);
	}

	void sealGeneration(uint64_t timeline_value, bool seal_writer)
	{
		if (!timeline_value)
			return;
		std::lock_guard<std::mutex> holder{lock};
		for (uint32_t i = 0; i < kBankCount; i++)
		{
			Bank &bank = banks[i];
			uint32_t expected = kStateClosed;
			if (bank.state.compare_exchange_strong(expected, kStateSealed,
			                                       std::memory_order_acq_rel, std::memory_order_acquire))
				bank.timeline.store(timeline_value, std::memory_order_release);
		}
		if (seal_writer)
		{
			uint32_t current = writer.load(std::memory_order_acquire);
			if (current < kBankCount)
			{
				Bank &cur = banks[current];
				if (cur.state.load(std::memory_order_acquire) == kStateWriter &&
				    cur.used.load(std::memory_order_acquire))
				{
					uint32_t next = kBankCount;
					for (uint32_t i = 0; i < kBankCount; i++)
					{
						if (i == current)
							continue;
						if (banks[i].state.load(std::memory_order_acquire) == kStateFree)
						{
							next = i;
							break;
						}
					}
					if (next < kBankCount)
					{
						Bank &nb = banks[next];
						nb.state.store(kStateWriter, std::memory_order_release);
						writer.store(next, std::memory_order_release);
						cur.timeline.store(timeline_value, std::memory_order_release);
						cur.state.store(kStateSealed, std::memory_order_release);
					}
				}
			}
		}
	}

	uint32_t bankCount() const
	{
		return kBankCount;
	}

	uint64_t bankTimeline(uint32_t bank) const
	{
		if (bank >= kBankCount)
			return 0;
		if (banks[bank].state.load(std::memory_order_acquire) != kStateSealed)
			return 0;
		return banks[bank].timeline.load(std::memory_order_acquire);
	}

	void retireBank(uint32_t bank)
	{
		if (bank >= kBankCount)
			return;
		std::lock_guard<std::mutex> holder{lock};
		Bank &b = banks[bank];
		uint32_t expected = kStateSealed;
		if (!b.state.compare_exchange_strong(expected, kStateRetiring,
		                                     std::memory_order_acq_rel, std::memory_order_acquire))
			return;
		clearBankBits(b);
		b.state.store(kStateFree, std::memory_order_release);
		agg_dirty.store(1, std::memory_order_release);
	}

	bool any() const
	{
		for (uint32_t i = 0; i < kBankCount; i++)
		{
			uint32_t state = banks[i].state.load(std::memory_order_acquire);
			if (state == kStateClosed || state == kStateSealed)
				return true;
			if (state == kStateWriter && banks[i].used.load(std::memory_order_acquire))
				return true;
		}
		return false;
	}

	bool markRange(PhobosBusyMap map, uint32_t addr, uint32_t bytes, uint32_t total_size)
	{
		uint32_t num_lines = numLines(total_size);
		if (!bytes || !num_lines)
			return false;
		{
			std::lock_guard<std::mutex> holder{lock};
			uint32_t current = writer.load(std::memory_order_acquire);
			if (current >= kBankCount)
				return false;
			Bank &bank = banks[current];
			if (bank.state.load(std::memory_order_acquire) != kStateWriter)
				return false;
			applyRangeBits(bankBits(bank, map), addr, bytes, total_size, num_lines);
			applyRangeBits(aggBits(map), addr, bytes, total_size, num_lines);
			bank.used.store(1, std::memory_order_release);
		}
		// Publish the pending-work flag only after the map bits are visible, so
		// a CPU/RSP barrier that observes the flag also observes every marked
		// line.
		if (notify_fn)
			notify_fn(notify_user);
		return true;
	}

	bool rangeHit(PhobosBusyMap map, uint32_t addr, uint32_t bytes, uint32_t total_size)
	{
		if (agg_dirty.load(std::memory_order_acquire))
		{
			std::lock_guard<std::mutex> holder{lock};
			if (agg_dirty.exchange(0, std::memory_order_acq_rel))
				rebuildAggregatesLocked();
		}
		return testRangeBits(aggBits(map), addr, bytes, total_size);
	}

private:
	static constexpr uint32_t kLineBytes = 16u;
	static constexpr uint32_t kWords = 8192u;
	static constexpr uint32_t kBankCount = 8u;
	static constexpr uint32_t kStateFree = 0u;
	static constexpr uint32_t kStateWriter = 1u;
	static constexpr uint32_t kStateClosed = 2u;
	static constexpr uint32_t kStateSealed = 3u;
	static constexpr uint32_t kStateRetiring = 4u;

	struct Bank
	{
		std::atomic<uint64_t> write_rdram[kWords];
		std::atomic<uint64_t> read_rdram[kWords];
		std::atomic<uint64_t> timeline{0};
		std::atomic<uint32_t> state{0};
		std::atomic<uint32_t> used{0};
	};

	Bank banks[kBankCount];
	std::mutex lock;
	std::atomic<uint32_t> writer{0};
	// Aggregate OR of all active generations for fast lock-free barrier queries.
	std::atomic<uint64_t> agg_write_rdram[kWords];
	std::atomic<uint64_t> agg_read_rdram[kWords];
	std::atomic<uint32_t> agg_dirty{0};
	NotifyFn notify_fn = nullptr;
	void *notify_user = nullptr;

	static std::atomic<uint64_t> *bankBits(Bank &bank, PhobosBusyMap map)
	{
		switch (map)
		{
		case PhobosBusyMap::WriteRdram: return bank.write_rdram;
		case PhobosBusyMap::ReadRdram: return bank.read_rdram;
		}
		return bank.write_rdram;
	}

	std::atomic<uint64_t> *aggBits(PhobosBusyMap map)
	{
		switch (map)
		{
		case PhobosBusyMap::WriteRdram: return agg_write_rdram;
		case PhobosBusyMap::ReadRdram: return agg_read_rdram;
		}
		return agg_write_rdram;
	}

	static void clearBankBits(Bank &bank)
	{
		for (uint32_t w = 0; w < kWords; w++)
		{
			bank.write_rdram[w].store(0, std::memory_order_relaxed);
			bank.read_rdram[w].store(0, std::memory_order_relaxed);
		}
		bank.timeline.store(0, std::memory_order_relaxed);
		bank.used.store(0, std::memory_order_relaxed);
	}

	void rebuildAggregatesLocked()
	{
		Bank *active[kBankCount];
		uint32_t active_count = 0;
		for (uint32_t i = 0; i < kBankCount; i++)
		{
			Bank &b = banks[i];
			uint32_t state = b.state.load(std::memory_order_acquire);
			if (state == kStateWriter || state == kStateClosed || state == kStateSealed)
				active[active_count++] = &b;
		}
		for (uint32_t w = 0; w < kWords; w++)
		{
			uint64_t awr = 0, arr = 0;
			for (uint32_t k = 0; k < active_count; k++)
			{
				Bank &b = *active[k];
				awr |= b.write_rdram[w].load(std::memory_order_relaxed);
				arr |= b.read_rdram[w].load(std::memory_order_relaxed);
			}
			agg_write_rdram[w].store(awr, std::memory_order_relaxed);
			agg_read_rdram[w].store(arr, std::memory_order_relaxed);
		}
	}

	static uint64_t lowMask(uint32_t last_bit)
	{
		return last_bit >= 63u ? ~0ull : ((1ull << (last_bit + 1u)) - 1ull);
	}

	static void markLineSpan(std::atomic<uint64_t> *bits, uint32_t line0, uint32_t line1)
	{
		uint32_t w0 = line0 >> 6u;
		uint32_t w1 = line1 >> 6u;
		uint32_t b0 = line0 & 63u;
		uint32_t b1 = line1 & 63u;
		if (w0 == w1)
		{
			bits[w0].fetch_or((~0ull << b0) & lowMask(b1), std::memory_order_relaxed);
			return;
		}
		bits[w0].fetch_or(~0ull << b0, std::memory_order_relaxed);
		for (uint32_t w = w0 + 1u; w < w1; w++)
			bits[w].fetch_or(~0ull, std::memory_order_relaxed);
		bits[w1].fetch_or(lowMask(b1), std::memory_order_relaxed);
	}

	static bool testLineSpan(const std::atomic<uint64_t> *bits, uint32_t line0, uint32_t line1)
	{
		uint32_t w0 = line0 >> 6u;
		uint32_t w1 = line1 >> 6u;
		uint32_t b0 = line0 & 63u;
		uint32_t b1 = line1 & 63u;
		if (w0 == w1)
			return (bits[w0].load(std::memory_order_relaxed) & (~0ull << b0) & lowMask(b1)) != 0;
		if (bits[w0].load(std::memory_order_relaxed) & (~0ull << b0))
			return true;
		for (uint32_t w = w0 + 1u; w < w1; w++)
			if (bits[w].load(std::memory_order_relaxed) != 0)
				return true;
		return (bits[w1].load(std::memory_order_relaxed) & lowMask(b1)) != 0;
	}

	static uint32_t numLines(uint32_t total_size)
	{
		if (total_size < kLineBytes)
			return 0;
		uint32_t lines = total_size / kLineBytes;
		if (lines > kWords * 64u)
			lines = kWords * 64u;
		return lines;
	}

	static void applyRangeBits(std::atomic<uint64_t> *bits, uint32_t addr, uint32_t bytes,
	                           uint32_t total_size, uint32_t num_lines)
	{
		uint32_t mask = total_size - 1u;
		if (bytes >= total_size)
		{
			uint32_t words = (num_lines + 63u) >> 6u;
			for (uint32_t w = 0; w < words; w++)
			{
				uint64_t m = (w + 1u == words) ? lowMask((num_lines - 1u) & 63u) : ~0ull;
				bits[w].fetch_or(m, std::memory_order_relaxed);
			}
		}
		else
		{
			uint32_t start = addr & mask;
			uint32_t last = (addr + bytes - 1u) & mask;
			uint32_t l0 = start / kLineBytes;
			uint32_t l1 = last / kLineBytes;
			if (l0 <= l1)
				markLineSpan(bits, l0, l1);
			else
			{
				markLineSpan(bits, l0, num_lines - 1u);
				markLineSpan(bits, 0, l1);
			}
		}
	}

	static bool testRangeBits(const std::atomic<uint64_t> *bits, uint32_t addr, uint32_t bytes,
	                          uint32_t total_size)
	{
		uint32_t num_lines = numLines(total_size);
		if (!bytes || !num_lines)
			return false;
		if (bytes >= total_size)
		{
			uint32_t words = (num_lines + 63u) >> 6u;
			for (uint32_t w = 0; w < words; w++)
				if (bits[w].load(std::memory_order_relaxed) != 0)
					return true;
			return false;
		}
		uint32_t mask = total_size - 1u;
		uint32_t start = addr & mask;
		uint32_t last = (addr + bytes - 1u) & mask;
		uint32_t l0 = start / kLineBytes;
		uint32_t l1 = last / kLineBytes;
		if (l0 <= l1)
			return testLineSpan(bits, l0, l1);
		return testLineSpan(bits, l0, num_lines - 1u) || testLineSpan(bits, 0, l1);
	}
};
}
