#ifndef DRIVER_NRC_COMEBACK_H
#define DRIVER_NRC_COMEBACK_H

#include <stddef.h>
#include <stdint.h>

/* One bounded retry; never shorten the AP's requested comeback interval.
 * Reject malformed, duplicate, zero, or excessive Timeout Interval IEs.
 */
static inline int nrc_assoc_comeback_delay(const uint8_t *ies, size_t len,
					 uint32_t *us)
{
	uint32_t tu = 0;
	int found = 0;

	if (!ies || !us)
		return 0;
	while (len) {
		uint8_t id, size;

		if (len < 2)
			return 0;
		id = ies[0];
		size = ies[1];
		ies += 2;
		len -= 2;
		if (size > len)
			return 0;
		if (id == 56) { /* Timeout Interval element */
			if (found || size != 5 || ies[0] != 3)
				return 0;
			tu = (uint32_t) ies[1] | ((uint32_t) ies[2] << 8) |
				((uint32_t) ies[3] << 16) |
				((uint32_t) ies[4] << 24);
			found = 1;
		}
		ies += size;
		len -= size;
	}
	if (!found || tu == 0 || tu > 2000)
		return 0;
	*us = tu * 1024u + 20000u; /* timer margin: 20 ms */
	return 1;
}

#endif /* DRIVER_NRC_COMEBACK_H */
