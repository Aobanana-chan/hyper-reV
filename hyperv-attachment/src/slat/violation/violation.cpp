#include "violation.hpp"
#include "../cr3/cr3.hpp"
#include "../hook/info.hpp"
#include "../hook/page_split.hpp"
#include "../../arch/current.hpp"

bool slat::violation::handle() noexcept
{
	// nothing is hooked until the shadow slat exists, and any nested cr3 that
	// isn't ours (e.g. the one vl1 runs on when vbs/hvci is up) must be left
	// untouched
	if (!cr3::shadow.flags)
		return false;

	const auto violation = arch::slat_violation();

	if (!violation.caused_by_translation)
		return false;

	if ((violation.access & page_perm::execute) == page_perm::none)
		return false;

	const auto page_gpa = violation.gpa & ~page_mask;
	const auto slat_cr3 = arch::slat_cr3();

	if (slat_cr3.flags == cr3::shadow.flags)
	{
		hook::handle_page_split(page_gpa);

		arch::set_slat_cr3(cr3::hyperv);
		arch::flush_slat_cache();
		return true;
	}

	if (slat_cr3.flags != cr3::hyperv.flags)
		return false;

	cstd::shared_lock guard(hook::mtx);

	for (const auto& hook : hook::list)
	{
		if ((hook.gpa & ~page_mask) != page_gpa)
			continue;

		arch::set_slat_cr3(cr3::shadow);
		arch::flush_slat_cache();
		return true;
	}

	return false;
}
