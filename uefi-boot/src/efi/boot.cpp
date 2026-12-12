#include "boot.hpp"
#include "image.hpp"

extern "C" {
#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Pi/PiMultiPhase.h>
#include <Protocol/MpService.h>
#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi.h>
}

namespace
{
	template <typename T>
	T read_unaligned(const void* const ptr) noexcept
	{
		const auto* const bytes = static_cast<const std::uint8_t*>(ptr);
		T val = 0;

		for (std::size_t i = 0; i < sizeof(T); ++i)
			val |= static_cast<T>(bytes[i]) << (i * 8);

		return val;
	}

	bool guids_equal(const EFI_GUID& a, const EFI_GUID& b) noexcept
	{
		const auto* pa = reinterpret_cast<const std::uint64_t*>(&a);
		const auto* pb = reinterpret_cast<const std::uint64_t*>(&b);
		return pa[0] == pb[0] && pa[1] == pb[1];
	}

	std::size_t count_madt_cpus(const EFI_ACPI_DESCRIPTION_HEADER* const madt) noexcept
	{
		if (!madt || madt->Length < sizeof(EFI_ACPI_2_0_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER))
			return 0;

		const auto* ptr = reinterpret_cast<const std::uint8_t*>(madt) + sizeof(EFI_ACPI_2_0_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER);
		const auto* end = reinterpret_cast<const std::uint8_t*>(madt) + madt->Length;
		std::size_t cpus = 0;

		while (ptr + 2 <= end)
		{
			const std::uint8_t type = ptr[0];
			const std::uint8_t len  = ptr[1];

			if (len < 2 || ptr + len > end)
				break;

			if (type == EFI_ACPI_2_0_PROCESSOR_LOCAL_APIC && len >= sizeof(EFI_ACPI_2_0_PROCESSOR_LOCAL_APIC_STRUCTURE))
			{
				const auto* lapic = reinterpret_cast<const EFI_ACPI_2_0_PROCESSOR_LOCAL_APIC_STRUCTURE*>(ptr);
				if ((lapic->Flags & EFI_ACPI_2_0_LOCAL_APIC_ENABLED) != 0)
					++cpus;
			}
			else if (type == 9 && len >= 16) // Processor Local x2APIC
			{
				const auto flags = read_unaligned<std::uint32_t>(ptr + 8);
				if ((flags & 1) != 0)
					++cpus;
			}

			ptr += len;
		}

		return cpus;
	}

	std::size_t query_acpi_cpu_count() noexcept
	{
		if (!gST || !gST->ConfigurationTable)
			return 0;

		const EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER* rsdp = nullptr;
		constexpr EFI_GUID acpi20_guid = EFI_ACPI_20_TABLE_GUID;
		constexpr EFI_GUID acpi_guid = EFI_ACPI_TABLE_GUID;

		for (UINTN i = 0; i < gST->NumberOfTableEntries; ++i)
		{
			if (guids_equal(gST->ConfigurationTable[i].VendorGuid, acpi20_guid))
			{
				rsdp = static_cast<const EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER*>(gST->ConfigurationTable[i].VendorTable);
				break;
			}
			if (guids_equal(gST->ConfigurationTable[i].VendorGuid, acpi_guid))
			{
				rsdp = static_cast<const EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER*>(gST->ConfigurationTable[i].VendorTable);
			}
		}

		if (!rsdp)
			return 0;

		if (rsdp->Revision >= 2 && rsdp->XsdtAddress != 0)
		{
			const auto* xsdt = reinterpret_cast<const EFI_ACPI_DESCRIPTION_HEADER*>(static_cast<std::uintptr_t>(rsdp->XsdtAddress));
			if (xsdt->Length >= sizeof(EFI_ACPI_DESCRIPTION_HEADER))
			{
				const auto count = (xsdt->Length - sizeof(EFI_ACPI_DESCRIPTION_HEADER)) / sizeof(std::uint64_t);
				const auto* entries = reinterpret_cast<const std::uint8_t*>(xsdt + 1);
				for (std::size_t i = 0; i < count; ++i)
				{
					const auto addr = read_unaligned<std::uint64_t>(entries + i * sizeof(std::uint64_t));
					const auto* hdr = reinterpret_cast<const EFI_ACPI_DESCRIPTION_HEADER*>(static_cast<std::uintptr_t>(addr));
					if (hdr && hdr->Signature == EFI_ACPI_2_0_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE)
						return count_madt_cpus(hdr);
				}
			}
		}

		if (rsdp->RsdtAddress != 0)
		{
			const auto* rsdt = reinterpret_cast<const EFI_ACPI_DESCRIPTION_HEADER*>(static_cast<std::uintptr_t>(rsdp->RsdtAddress));
			if (rsdt->Length >= sizeof(EFI_ACPI_DESCRIPTION_HEADER))
			{
				const auto count = (rsdt->Length - sizeof(EFI_ACPI_DESCRIPTION_HEADER)) / sizeof(std::uint32_t);
				const auto* entries = reinterpret_cast<const std::uint8_t*>(rsdt + 1);
				for (std::size_t i = 0; i < count; ++i)
				{
					const auto addr = read_unaligned<std::uint32_t>(entries + i * sizeof(std::uint32_t));
					const auto* hdr = reinterpret_cast<const EFI_ACPI_DESCRIPTION_HEADER*>(static_cast<std::uintptr_t>(addr));
					if (hdr && hdr->Signature == EFI_ACPI_2_0_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE)
						return count_madt_cpus(hdr);
				}
			}
		}

		return 0;
	}

	std::size_t query_cpu_count() noexcept
	{
		EFI_MP_SERVICES_PROTOCOL* mp = nullptr;

		if (gBS->LocateProtocol(&gEfiMpServiceProtocolGuid, nullptr, reinterpret_cast<void**>(&mp)) == EFI_SUCCESS && mp)
		{
			UINTN total = 0, enabled = 0;
			if (mp->GetNumberOfProcessors(mp, &total, &enabled) == EFI_SUCCESS && total > 0)
				return static_cast<std::size_t>(total);
		}

		return query_acpi_cpu_count();
	}
}

efi::status efi::find_boot_info() noexcept
{
	const auto curr = image::curr();
	const auto curr_info = curr.info();

	if (!curr_info)
		return curr_info.error();

	const handle dev = (*curr_info)->device_handle;

	EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* native = nullptr;

	const status stat = gBS->HandleProtocol(dev, &gEfiSimpleFileSystemProtocolGuid,
	                                        reinterpret_cast<void**>(&native));

	if (!stat)
		return stat;

	file_system fs{ native };

	auto vol = fs.volume();

	if (!vol)
		return vol.error();

	boot_partition = cstd::move(*vol);
	boot_device = dev;
	curr_phys_base = (*curr_info)->image_base;
	curr_img_size = (*curr_info)->image_size;
	cpu_count = query_cpu_count();

	return success;
}
