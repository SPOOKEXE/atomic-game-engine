#pragma once

#include <atomic>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <iterator>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

// An array that copies of it share until one of them is written.
//
// For the big arrays of a component that is the same in several worlds of one
// process. Each world still owns its row: what a world writes, no other sees. Only the
// bytes nobody changed are held once.
//
// @tier L0 · shared

namespace engine::core {

	// Reads as a constant `std::vector`. A write asks for `Edit` first, which gives this
	// array bytes of its own when others hold the same ones.
	//
	// One thread at a time may use one array, as with a vector. Arrays that share their
	// bytes may be used from different threads.
	template <class T> class SharedArray {
	  public:
		using value_type = T;
		using const_iterator = typename std::vector<T>::const_iterator;

		SharedArray() = default;
		// Takes the values over without a copy.
		SharedArray(std::vector<T> values)
			: Held(values.empty() ? nullptr : std::make_shared<std::vector<T>>(std::move(values))) {
		}
		SharedArray(std::initializer_list<T> values) : SharedArray(std::vector<T>(values)) {
		}

		const std::vector<T> &Read() const noexcept {
			static const std::vector<T> none;
			return Held != nullptr ? *Held : none;
		}
		operator const std::vector<T> &() const noexcept {
			return Read();
		}

		// The values to write to, seen by this array alone. Good until the array is copied.
		std::vector<T> &Edit() {
			if (Held == nullptr) {
				Held = std::make_shared<std::vector<T>>();
			} else if (Held.use_count() != 1) {
				Held = std::make_shared<std::vector<T>>(*Held);
			} else {
				// The last other holder may have read on another thread just before it let go.
				std::atomic_thread_fence(std::memory_order_acquire);
			}
			return *Held;
		}

		// The values, moved out when no other array holds them. Leaves this one empty.
		std::vector<T> Take() {
			std::vector<T> taken = std::move(Edit());
			Held.reset();
			return taken;
		}

		// Writes with the names a vector has. Each asks for `Edit`, so a loop over single
		// elements asks for it once itself.
		//@{
		void push_back(const T &value) {
			Edit().push_back(value);
		}
		void resize(size_t count, const T &value = {}) {
			Edit().resize(count, value);
		}
		void assign(size_t count, const T &value) {
			Edit().assign(count, value);
		}
		template <std::input_iterator Input> void assign(Input first, Input last) {
			Edit().assign(first, last);
		}
		//@}

		// Keeps the room it has, as a vector does, when nothing else holds the values.
		void clear() noexcept {
			if (Held.use_count() == 1)
				Edit().clear();
			else
				Held.reset();
		}
		void swap(SharedArray &other) noexcept {
			Held.swap(other.Held);
		}

		size_t size() const noexcept {
			return Read().size();
		}
		bool empty() const noexcept {
			return Read().empty();
		}
		const T *data() const noexcept {
			return Read().data();
		}
		const T &operator[](size_t index) const noexcept {
			return Read()[index];
		}
		const T &front() const noexcept {
			return Read().front();
		}
		const T &back() const noexcept {
			return Read().back();
		}
		const_iterator begin() const noexcept {
			return Read().begin();
		}
		const_iterator end() const noexcept {
			return Read().end();
		}

		// Whether both hold the very same bytes, which needs no look at them.
		bool SharesWith(const SharedArray &other) const noexcept {
			return Held == other.Held;
		}
		friend bool operator==(const SharedArray &left, const SharedArray &right) {
			return left.SharesWith(right) || left.Read() == right.Read();
		}
		friend bool operator==(const SharedArray &left, const std::vector<T> &right) {
			return left.Read() == right;
		}

	  private:
		std::shared_ptr<std::vector<T>> Held;
	};
}
