#include "first.hpp"
#include "../../arch/defs.hpp"
#include "../../mem/map.hpp"
#include "../../vcpu/vcpu.hpp"
#include "../../slat/slat.hpp"
#include "../../slat/cr3/cr3.hpp"
#include "../../slat/hook/hook.hpp"
#include "../../intr/nmi.hpp"

#include <atomic.hpp>
#include <boot_info.hpp>
#include <crt.hpp>

namespace
{
	phys_range boot_img;

	void wipe_boot_img() noexcept
	{
		// boot_img is only valid once the attachment has been initialised with the
		// boot_info (see first::init); never memset through a zero range.
		if (!boot_img.base || !boot_img.size)
			return;

		const auto img_base = mem::map_phys<std::uint8_t*>(boot_img.base);

		cstd::crt::memset(img_base, 0, boot_img.size);
	}
}

void vmexit::first::init(const boot_info& bi)
{
	boot_img = bi.boot_img;
}

void vmexit::first::handle()
{
	static cstd::atomic<bool> handled;

	if (handled.load(cstd::memory_order::relaxed))
		return;

	if (handled.exchange(true))
		return;

	wipe_boot_img();
	slat::init();
	intr::nmi::init();
}

void vmexit::first::handle_non_bsp()
{
	static cstd::atomic<bool> handled;

	if (handled.load(cstd::memory_order::relaxed))
		return;

	if (vcpu::is_bsp())
		return;

	if (handled.exchange(true))
		return;

	// the shadow is taken by the first hook, which hides this for itself
	slat::hook::hide_heap();
}
