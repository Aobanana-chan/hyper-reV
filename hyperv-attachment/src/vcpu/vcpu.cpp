#include "vcpu.hpp"
#include <array.hpp>
#include <boot_info.hpp>
#include <intrin.h>

namespace
{
	constexpr std::size_t max_vcpus = 512;

	std::uint32_t curr_cpu_id_gs_off = 0;
	cstd::array<vcpu, max_vcpus> vcpus;
	cstd::atomic<std::size_t> vcpu_count{ 0 };
}

void vcpu::init(const boot_info& bi)
{
	curr_cpu_id_gs_off = bi.curr_cpu_id_gs_off;
	const auto initial = bi.cpu_count < max_vcpus ? bi.cpu_count : max_vcpus;
	vcpu_count.store(initial, cstd::memory_order::relaxed);
}

std::size_t vcpu::count()
{
	return vcpu_count.load(cstd::memory_order::relaxed);
}

std::size_t vcpu::max_count()
{
	return max_vcpus;
}

std::size_t vcpu::curr_id()
{
	if (!curr_cpu_id_gs_off)
		return 0;

	return __readgsdword(curr_cpu_id_gs_off);
}

bool vcpu::is_bsp()
{
	constexpr std::size_t bsp_id = 0;

	return curr_id() == bsp_id;
}

vcpu& vcpu::curr()
{
	const auto id = curr_id();
	const auto safe_id = id < max_vcpus ? id : 0;

	auto known = vcpu_count.load(cstd::memory_order::relaxed);
	while (safe_id + 1 > known &&
	       !vcpu_count.compare_exchange_weak(known, safe_id + 1))
	{
	}

	return vcpus[safe_id];
}

vcpu& vcpu::get(const std::size_t id)
{
	return vcpus[id < max_vcpus ? id : 0];
}
