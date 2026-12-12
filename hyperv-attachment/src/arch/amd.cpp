#include "amd.hpp"
#include <boot_info.hpp>
#include <array.hpp>
#include <crt.hpp>
#include <intrin.h>

namespace
{
	constexpr std::size_t vmcb_gadget_size = 27;

	cstd::array<std::uint8_t, vmcb_gadget_size> vmcb_gadget;

	bool nested = false;
	bool has_flush_by_asid = false;

	void setup_vmcb_gadget(const std::uint8_t* const gadget)
	{
		if (!gadget)
			return;

		constexpr std::uint32_t gadget_end = 23;

		const auto end_loc = vmcb_gadget.data() + gadget_end;

		cstd::crt::memcpy(vmcb_gadget.data(), gadget, gadget_end);

		if (gadget[25] == 0x08) // requires deref of rax
		{
			constexpr cstd::array<std::uint8_t, 4> ret_bytes = {
				0x48, 0x8B, 0x00, // mov rax, [rax]
				0xC3 // ret
			};

			cstd::crt::memcpy(end_loc, ret_bytes.data(), sizeof(ret_bytes));
		}
		else
		{
			*end_loc = 0xC3; // ret
		}
	}

	// detects whether another (outer) hypervisor is below us, which is the case
	// whenever we get loaded inside a vm with nested virtualization enabled
	bool detect_nested_hypervisor() noexcept
	{
		int regs[4]{};

		__cpuid(regs, 1);
		if ((regs[2] & (1 << 31)) == 0)
			return false;

		// "Microsoft Hv" vendor leaf, only the outer hypervisor serves this
		__cpuid(regs, 0x40000000);

		return regs[1] == 0x7263694D /*Micr*/ &&
		       regs[2] == 0x666F736F /*osof*/ &&
		       regs[3] == 0x76482074 /*t Hv*/;
	}

	bool detect_flush_by_asid() noexcept
	{
		int regs[4]{};

		__cpuid(regs, static_cast<int>(0x80000000u));
		if (static_cast<std::uint32_t>(regs[0]) < 0x8000000Au)
			return false;

		__cpuid(regs, static_cast<int>(0x8000000Au));
		return (static_cast<std::uint32_t>(regs[3]) & (1u << 6)) != 0;
	}
}

void amd::init(const boot_info& bi)
{
	setup_vmcb_gadget(bi.vmcb_gadget);

	nested = detect_nested_hypervisor();
	has_flush_by_asid = detect_flush_by_asid();
}

bool amd::nested_hypervisor()
{
	return nested;
}

bool amd::flush_by_asid()
{
	return has_flush_by_asid;
}

struct vmcb* amd::vmcb()
{
	using vmcb_gadget_fn = struct vmcb*(*)();
	const auto fn = reinterpret_cast<vmcb_gadget_fn>(vmcb_gadget.data());

	return fn();
}
