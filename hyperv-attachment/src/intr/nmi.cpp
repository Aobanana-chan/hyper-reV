#include "nmi.hpp"
#include "idt.hpp"
#include "../arch/current.hpp"
#include "../slat/hook/cache.hpp"
#include <apic.h>

namespace
{
	apic::controller* apic_inst = nullptr;
}

void intr::nmi::init() noexcept
{
#if defined(ARCH_INTEL)
	// Only Intel uses the APIC to broadcast NMIs for SLAT flushes.  On AMD the cache
	// is drained from guest NMI exits / VM exits, and driving the local APIC from the
	// hypervisor context is harmful in some configurations (e.g. VBS disabled, where
	// the root partition's APIC is left disabled and forcing x2APIC wedges the VM).
	apic_inst = apic::controller::create_instance();

	idt::hook_nmi();
#endif
}

void intr::nmi::process() noexcept
{
	slat::cache::handle();
}

void intr::nmi::send_all_but_self() noexcept
{
	if (!apic_inst)
		return;

	apic_inst->send_nmi(apic::icr_destination_shorthand::all_but_self);
}
