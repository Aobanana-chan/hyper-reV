#include "hook.hpp"
#include "info.hpp"
#include "../cr3/cr3.hpp"
#include "../cr3/split.hpp"
#include "../../arch/current.hpp"
#include "../../mem/alloc/page.hpp"
#include "../../mem/map.hpp"
#include "../../vcpu/vcpu.hpp"
#include "cache.hpp"
#include <array.hpp>

namespace
{
	constexpr phys_addr large_page_2mb_mask = (1ULL << large_page_shift) - 1;

	constexpr std::size_t retired_pt_cap = 16;
	cstd::array<void*, retired_pt_cap> retired_pts{};
	std::size_t retired_pt_head = 0;

	bool any_flush_pending() noexcept
	{
		bool pending = false;

		vcpu::foreach([&pending](vcpu& cpu, std::size_t)
		{
			if (cpu.flush_needed.load(cstd::memory_order::relaxed))
				pending = true;
		});

		return pending;
	}

	void drain_retired_pts_if_safe() noexcept
	{
		if (any_flush_pending())
			return;

		for (auto& slot : retired_pts)
		{
			if (slot)
			{
				mem::page::free(slot);
				slot = nullptr;
			}
		}
	}

	void retire_pt(void* const pt) noexcept
	{
		if (!pt)
			return;

		if (retired_pts[retired_pt_head])
			mem::page::free(retired_pts[retired_pt_head]);

		retired_pts[retired_pt_head] = pt;
		retired_pt_head = (retired_pt_head + 1) % retired_pt_cap;
	}

	bool hook_in_merge_range(const phys_addr gpa) noexcept
	{
		const auto base = gpa & ~large_page_2mb_mask;

		for (const auto& entry : slat::hook::list)
		{
			if ((entry.gpa & ~large_page_2mb_mask) == base)
				return true;
		}

		return false;
	}

	// its own lock, since the hiding below takes hook::mtx for itself
	cstd::mutex shadow_mtx;

	bool ensure_shadow() noexcept
	{
		cstd::lock_guard guard(shadow_mtx);

		if (slat::cr3::shadow.flags)
			return true;

		slat::cr3::init_shadow();

		if (!slat::cr3::shadow.flags)
			return false;

		return slat::hook::hide_heap();
	}
}

void slat::hook::init(const boot_info& bi) noexcept
{
	init_hide(bi);
}

bool slat::hook::add(const phys_addr gpa, const phys_addr shadow_hpa) noexcept
{
	if (!ensure_shadow())
		return false;

	{
		cstd::lock_guard guard(hook::mtx);

		drain_retired_pts_if_safe();

		auto* orig_pte = cr3::find_split_leaf(cr3::hyperv, gpa);
		if (!orig_pte)
			return false;

		auto* shadow_pte = cr3::find_split_leaf(cr3::shadow, gpa);
		if (!shadow_pte)
			return false;

		const auto original_hpa = orig_pte->page_frame_number << page_shift;

		arch::slat_set_perm(*orig_pte, page_perm::rw);

		shadow_pte->page_frame_number = shadow_hpa >> page_shift;
		arch::slat_set_perm(*shadow_pte, page_perm::rwx);

		list.push_front({ gpa, original_hpa, shadow_hpa });
	}

	cache::flush_all();
	return true;
}

bool slat::hook::remove(const phys_addr gpa) noexcept
{
	bool found = false;

	{
		cstd::lock_guard guard(hook::mtx);

		drain_retired_pts_if_safe();

		list.remove_if([gpa, &found](const info& entry)
		{
			if (entry.gpa != gpa)
				return false;

			found = true;

			if (auto* orig_pte = cr3::find_split_leaf(cr3::hyperv, gpa))
				arch::slat_set_perm(*orig_pte, page_perm::rwx);

			if (auto* shadow_pte = cr3::find_split_leaf(cr3::shadow, gpa))
			{
				shadow_pte->page_frame_number = entry.original_hpa >> page_shift;
				arch::slat_set_perm(*shadow_pte, page_perm::rwx);
			}

			return true;
		});

		if (found && !hook_in_merge_range(gpa))
		{
			void* hyperv_pt = nullptr;
			void* shadow_pt = nullptr;

			if (cr3::merge(cr3::hyperv, gpa, &hyperv_pt))
				retire_pt(hyperv_pt);

			if (cr3::merge(cr3::shadow, gpa, &shadow_pt))
				retire_pt(shadow_pt);
		}
	}

	if (found)
		cache::flush_all();

	return found;
}
