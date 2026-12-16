// SPDX-License-Identifier: GPL-2.0-only
#include <arch/smp/smp.h>
#include <console/console.h>
#include <device/mmio.h>
#include <soc/addressmap.h>
#include <soc/memory.h>

unsigned int sg2042_socket_count(void)
{
	return (read32((void *)SG2042_TOP_CONF_INFO) & BIT(15)) ? 2 : 1;
}

unsigned int smp_get_hart_count(void)
{
	unsigned int count = sg2042_socket_count() * SG2042_HARTS_PER_SOCKET;

	if (count > CONFIG_MAX_CPUS)
		die("SG2042 hart count exceeds the reserved stacks");
	return count;
}

bool smp_hart_is_present(unsigned int hartid)
{
	static uint32_t disabled[2] = { UINT32_MAX, UINT32_MAX };
	unsigned int socket = hartid / SG2042_HARTS_PER_SOCKET;
	unsigned int first = socket * SG2042_CLUSTERS_PER_SOCKET;
	uintptr_t offset = socket * SG2042_SOCKET_STRIDE;

	if (socket >= ARRAY_SIZE(disabled))
		return false;
	if (disabled[socket] == UINT32_MAX) {
		uint32_t mask = 0;

		for (unsigned int i = 0; i < SG2042_CLUSTERS_PER_SOCKET; i++) {
			if (read32((void *)(offset + SG2042_MP_CONTROL(i))))
				continue;
			/* MP_STATUS contains the cluster's assigned global ID. */
			unsigned int id = read32((void *)(offset + SG2042_MP_STATUS(i)));

			if (id < first || id >= first + SG2042_CLUSTERS_PER_SOCKET)
				die("Invalid SG2042 cluster ID");
			mask |= BIT(id - first);
		}
		disabled[socket] = mask;
	}

	return !(disabled[socket] & BIT(hartid / 4 - first));
}
