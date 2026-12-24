// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: our own references to the game's objects (shapes, nodes, textures).
//
// Like RE::NiPointer: a reference is given up where it is dropped (test 80 went back to that; see Drop). ReleaseLater /
// ReleaseHeld below are kept for a deferred release but nothing uses them now. The body reader's worker hands its request and
// raw shapes to the main thread instead (FluidGame.cpp BuildRig, 12-10 review), so the game's shapes are not freed on it.
#pragma once

#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

namespace kk
{
	// made once and never destroyed: our static references are dropped at the game's exit too, after other statics are gone
	struct HeldBin
	{
		std::mutex                    lock;
		std::vector<RE::NiRefObject*> dropped;
	};
	inline HeldBin& Bin()
	{
		static HeldBin* bin = new HeldBin();
		return *bin;
	}

	// any thread: the reference is given up at the main thread's next ReleaseHeld
	inline void ReleaseLater(RE::NiRefObject* a_obj)
	{
		auto&            b = Bin();
		std::scoped_lock l(b.lock);
		b.dropped.push_back(a_obj);
	}
	// main thread, outside the game's draw (an SKSE task): the references dropped since the last call are given up here
	inline std::size_t ReleaseHeld()
	{
		std::vector<RE::NiRefObject*> now;
		{
			auto&            b = Bin();
			std::scoped_lock l(b.lock);
			now.swap(b.dropped);
		}
		for (auto* p : now) {
			p->DecRefCount();   // (an object freed here may drop more of ours: they wait for the next call)
		}
		return now.size();
	}
	// how many wait (log)
	inline std::size_t HeldWaiting()
	{
		auto&            b = Bin();
		std::scoped_lock l(b.lock);
		return b.dropped.size();
	}

	template <class T>
	class Held
	{
	public:
		using element_type = T;

		constexpr Held() noexcept = default;
		constexpr Held(std::nullptr_t) noexcept {}
		template <class Y, std::enable_if_t<std::is_convertible_v<Y*, T*>, int> = 0>
		explicit Held(Y* a_rhs) : _ptr(a_rhs) { Hold(); }
		template <class Y, std::enable_if_t<std::is_convertible_v<Y*, T*>, int> = 0>
		Held(const RE::NiPointer<Y>& a_rhs) : _ptr(a_rhs.get()) { Hold(); }
		Held(const Held& a_rhs) : _ptr(a_rhs._ptr) { Hold(); }
		template <class Y, std::enable_if_t<std::is_convertible_v<Y*, T*>, int> = 0>
		Held(const Held<Y>& a_rhs) : _ptr(a_rhs.get()) { Hold(); }
		Held(Held&& a_rhs) noexcept : _ptr(std::exchange(a_rhs._ptr, nullptr)) {}
		~Held() { Drop(); }

		Held& operator=(const Held& a_rhs)
		{
			if (this != &a_rhs) {
				Held(a_rhs).swap(*this);
			}
			return *this;
		}
		Held& operator=(Held&& a_rhs) noexcept
		{
			if (this != &a_rhs) {
				Drop();
				_ptr = std::exchange(a_rhs._ptr, nullptr);
			}
			return *this;
		}
		template <class Y, std::enable_if_t<std::is_convertible_v<Y*, T*>, int> = 0>
		Held& operator=(const RE::NiPointer<Y>& a_rhs)
		{
			Held(a_rhs).swap(*this);
			return *this;
		}
		Held& operator=(std::nullptr_t)
		{
			reset();
			return *this;
		}

		void reset() { Drop(); }
		template <class Y, std::enable_if_t<std::is_convertible_v<Y*, T*>, int> = 0>
		void reset(Y* a_ptr)
		{
			Held(a_ptr).swap(*this);
		}
		void swap(Held& a_rhs) noexcept { std::swap(_ptr, a_rhs._ptr); }

		[[nodiscard]] constexpr T* get() const noexcept { return _ptr; }
		[[nodiscard]] explicit constexpr operator bool() const noexcept { return _ptr != nullptr; }
		[[nodiscard]] constexpr T& operator*() const noexcept { return *_ptr; }
		[[nodiscard]] constexpr T* operator->() const noexcept { return _ptr; }

	private:
		void Hold()
		{
			if (_ptr) {
				_ptr->IncRefCount();
			}
		}
		void Drop()
		{
			// (test 80, 12-06) given up at once again, as RE::NiPointer does: the waiting made the game crash (a bone read from an
			// old shape's skin after its skeleton was gone: its reference taken on freed memory and given up later, when the memory
			// held something else). Test 79 found the freeze's real cause (an old Womb.nif), so the waiting was never needed.
			if (auto p = std::exchange(_ptr, nullptr)) {
				p->DecRefCount();
			}
		}

		T* _ptr = nullptr;
	};

	template <class T, class U>
	[[nodiscard]] bool operator==(const Held<T>& a_l, const Held<U>& a_r) noexcept { return a_l.get() == a_r.get(); }
	template <class T>
	[[nodiscard]] bool operator==(const Held<T>& a_l, std::nullptr_t) noexcept { return !a_l; }
	template <class T, class Y>
	[[nodiscard]] bool operator==(const Held<T>& a_l, const Y* a_r) noexcept { return a_l.get() == a_r; }
}
