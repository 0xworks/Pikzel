#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <type_traits>

// A fixed-capacity, lock-free queue for exactly one producer thread and one consumer thread.
//
// The game thread and the audio thread talk through two of these (see Mixer.h). The audio thread
// must never wait on a lock, as the heap's or a mutex's: a lock held by the game thread when the
// platform asks for samples would make the buffer late, which is heard as a click. With one
// producer and one consumer no lock is needed at all. The queue is a ring buffer with two
// indices: the producer alone writes m_Tail, the consumer alone writes m_Head, and each only reads
// the other's.
//
// The memory ordering is what makes it correct. The producer writes the element, then publishes it
// by storing the new tail with release ordering; the consumer loads the tail with acquire ordering
// before reading the element, so it is guaranteed to see the element's contents, not whatever was
// in the slot before. The same pairing on the head tells the producer when the consumer has
// finished with a slot, so it can be reused.
//
// The indices only ever increase, and wrap around through the full range of std::size_t; the slot
// is the index modulo Capacity, which is a power of two so that the modulo is a mask. Counting
// this way, rather than keeping indices within the capacity, tells a full queue (tail - head ==
// Capacity) from an empty one (tail == head) without wasting a slot.
//
// T must be trivially copyable: elements are copied in and out, and nothing is ever constructed or
// destroyed on the consumer's thread.
namespace Pikzel {

template<typename T, std::size_t Capacity>
class SpscQueue {
   static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
   static_assert(std::is_trivially_copyable_v<T>, "Elements are copied between threads, so must be trivially copyable");

public:
   // Producer only. Returns false, leaving the queue as it was, if it is full.
   bool Push(const T& value) {
      const std::size_t tail = m_Tail.load(std::memory_order_relaxed);
      if (tail - m_Head.load(std::memory_order_acquire) == Capacity) {
         return false;
      }
      m_Elements[tail & (Capacity - 1)] = value;
      m_Tail.store(tail + 1, std::memory_order_release);
      return true;
   }

   // Consumer only. Empty if there is nothing to take.
   std::optional<T> Pop() {
      const std::size_t head = m_Head.load(std::memory_order_relaxed);
      if (head == m_Tail.load(std::memory_order_acquire)) {
         return std::nullopt;
      }
      const T value = m_Elements[head & (Capacity - 1)];
      m_Head.store(head + 1, std::memory_order_release);
      return value;
   }

private:
   std::array<T, Capacity> m_Elements{};
   // A queue under heavy traffic would put these on separate cache lines (alignas(64)), so that
   // the two threads writing them do not keep taking the line from each other ("false sharing").
   // The mixer's queues carry a few hundred elements a second, where that costs nothing
   // measurable, so they share one.
   std::atomic<std::size_t> m_Head = 0;
   std::atomic<std::size_t> m_Tail = 0;
};

}
