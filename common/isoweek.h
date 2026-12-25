/* The weeks' numbers, as ISO 8601 has them (and Windows, in most of the world): a week goes from Monday to Sunday and is
 * its Thursday's year's; the year's first has its first Thursday in it. */
#ifndef DESKPAD_ISOWEEK_H
#define DESKPAD_ISOWEEK_H

/* a day's number, counted from 1 March of the year 0 (month 1 to 12; days past the month's end or before its first, too) */
static inline long day_number(int y, int month, int d)
{
	y -= month < 3, month += month < 3 ? 9 : -3;   /* (years that end in February: the 29th comes last) */
	return 365L * y + y / 4 - y / 100 + y / 400 + (153 * month + 2) / 5 + d - 1;
}

/* the number of the week that day is in: 1 to 53 */
static inline int iso_week(int y, int month, int d)
{
	long n = day_number(y, month, d);
	long thursday = n - (n + 2) % 7 + 3;   /* (1 March of the year 0 was a Wednesday) */
	if (thursday >= day_number(y + 1, 1, 1))
		y++;
	else if (thursday < day_number(y, 1, 1))
		y--;
	return (int)((thursday - day_number(y, 1, 1)) / 7) + 1;
}

#endif
