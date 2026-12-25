/* weeks: the number of the week each day is in (common/isoweek.h), a line a year, for desktest.py to hold against Python's:
 * 1970 to 2100 whole, the rest of what the calendar goes through at the years' ends and at February's */
#include "isoweek.h"

#include <stdio.h>

int main(void)
{
	static const int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	for (int y = 1601; y < 9999; y++, putchar('\n'))
		for (int m = 1; m <= 12; m++)
			for (int d = 1; d <= days[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0)); d++)
				if ((y >= 1970 && y <= 2100) || (m == 1 && d < 8) || (m == 12 && d > 24) || (m == 2 && d > 26))
					printf("%d ", iso_week(y, m, d));
	for (int d = -40; d <= 40; d++)   /* (a day before a month's first, or after its last) */
		printf("%d ", iso_week(2027, 1, d));
	return 0;
}
