/* What each function does and what its arguments are, said while a formula's typed: under the names that begin so, and
 * within a function's brackets, the argument that's being typed in bold. */
#include "../../common/i18n.h"
#include "functions.h"
#include "sheet.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the arguments' names, for the translations (they're looked up one by one) */
__attribute__((unused)) static const char *const words[] = {
	N_("number"), N_("value"), N_("condition"), N_("if true"), N_("if false"), N_("range"), N_("position"), N_("order"), N_("fraction"), N_("quarter"),
	N_("known y"), N_("known x"), N_("function"), N_("criterion"), N_("sum range"), N_("average range"), N_("if error"), N_("case"), N_("result"),
	N_("digits"), N_("divisor"), N_("power"), N_("base"), N_("angle"), N_("x"), N_("y"), N_("multiple"), N_("chosen"), N_("from"), N_("to"), N_("text"),
	N_("characters"), N_("start"), N_("separator"), N_("skip empty"), N_("find"), N_("new text"), N_("which"), N_("times"), N_("format"), N_("year"),
	N_("month"), N_("day"), N_("hour"), N_("minute"), N_("second"), N_("date"), N_("time"), N_("first day"), N_("months"), N_("end date"),
	N_("start date"), N_("method"), N_("unit"), N_("holidays"), N_("days"), N_("look for"), N_("column"), N_("near"), N_("row"), N_("result range"),
	N_("if none"), N_("match"), N_("cell"), N_("rows"), N_("columns"), N_("height"), N_("width"), N_("A1 style"), N_("kind"), N_("sheet"),
	N_("address"), N_("rate"), N_("periods"), N_("present value"), N_("future value"), N_("at start"), N_("payment"), N_("guess"), N_("period"),
	N_("cost"), N_("salvage"), N_("nominal rate"), N_("effective rate")};

/* by what does the work; [one that can be left out]; ...: the last of them, or its pair or three, over again */
static const struct { const char *args, *about; } help[] = {
	[F_SUM] = {"number,[number]...", N_("Adds numbers together.")},
	[F_AVERAGE] = {"number,[number]...", N_("The average of the numbers.")},
	[F_MIN] = {"number,[number]...", N_("The least of the numbers.")},
	[F_MAX] = {"number,[number]...", N_("The greatest of the numbers.")},
	[F_COUNT] = {"value,[value]...", N_("How many of them are numbers.")},
	[F_COUNTA] = {"value,[value]...", N_("How many cells have something in them.")},
	[F_IF] = {"condition,if true,[if false]", N_("One value when the condition is true, another when it isn't.")},
	[F_PRODUCT] = {"number,[number]...", N_("Multiplies the numbers together.")},
	[F_SUMSQ] = {"number,[number]...", N_("The sum of the numbers' squares.")},
	[F_STDEV] = {"number,[number]...", N_("The standard deviation, estimated from a sample.")},
	[F_STDEVP] = {"number,[number]...", N_("The standard deviation of all there is.")},
	[F_VAR] = {"number,[number]...", N_("The variance, estimated from a sample.")},
	[F_VARP] = {"number,[number]...", N_("The variance of all there is.")},
	[F_MEDIAN] = {"number,[number]...", N_("The number in the middle, once they're in order.")},
	[F_MODE] = {"number,[number]...", N_("The number that comes up most often.")},
	[F_LARGE] = {"range,position", N_("The 1st, 2nd, 3rd... greatest number.")},
	[F_SMALL] = {"range,position", N_("The 1st, 2nd, 3rd... least number.")},
	[F_RANK] = {"number,range,[order]", N_("A number's place among others; order 1: from the least up.")},
	[F_PERCENTILE] = {"range,fraction", N_("The number below which that fraction of them are (0 to 1).")},
	[F_QUARTILE] = {"range,quarter", N_("The numbers' quartile (0 to 4).")},
	[F_COUNTBLANK] = {"range", N_("How many cells are empty.")},
	[F_CORREL] = {"range,range", N_("How closely two sets of numbers go together (-1 to 1).")},
	[F_SLOPE] = {"known y,known x", N_("The slope of the line that fits the points best.")},
	[F_INTERCEPT] = {"known y,known x", N_("Where the line that fits the points best crosses the y axis.")},
	[F_GEOMEAN] = {"number,[number]...", N_("The geometric mean of the numbers.")},
	[F_SUBTOTAL] = {"function,range,[range]...", N_("A total of the rows shown: 9 sum, 1 average, 2 count, 4 maximum, 5 minimum.")},
	[F_SUMPRODUCT] = {"range,[range]...", N_("Multiplies the ranges cell by cell and adds the results.")},
	[F_SUMIF] = {"range,criterion,[sum range]", N_("Adds the cells that meet a criterion.")},
	[F_COUNTIF] = {"range,criterion", N_("How many cells meet a criterion.")},
	[F_AVERAGEIF] = {"range,criterion,[average range]", N_("The average of the cells that meet a criterion.")},
	[F_SUMIFS] = {"sum range,range,criterion...", N_("Adds the cells that meet every criterion.")},
	[F_COUNTIFS] = {"range,criterion...", N_("How many rows meet every criterion.")},
	[F_AVERAGEIFS] = {"average range,range,criterion...", N_("The average of the cells that meet every criterion.")},
	[F_MAXIFS] = {"range,range,criterion...", N_("The greatest of the cells that meet every criterion.")},
	[F_MINIFS] = {"range,range,criterion...", N_("The least of the cells that meet every criterion.")},
	[F_IFERROR] = {"value,if error", N_("A value, or another when it's an error.")},
	[F_IFNA] = {"value,if error", N_("A value, or another when it's #N/A.")},
	[F_IFS] = {"condition,if true...", N_("The value of the first condition that's true.")},
	[F_SWITCH] = {"value,case,result...", N_("The result that goes with the case equal to the value.")},
	[F_CHOOSE] = {"position,value,[value]...", N_("The 1st, 2nd, 3rd... of the values.")},
	[F_AND] = {"condition,[condition]...", N_("True when all the conditions are.")},
	[F_OR] = {"condition,[condition]...", N_("True when any of the conditions is.")},
	[F_XOR] = {"condition,[condition]...", N_("True when an odd number of the conditions are.")},
	[F_NOT] = {"condition", N_("True when the condition is false.")},
	[F_TRUE] = {"", N_("The value TRUE.")},
	[F_FALSE] = {"", N_("The value FALSE.")},
	[F_ROUND] = {"number,digits", N_("Rounds to that many decimal places.")},
	[F_ROUNDUP] = {"number,digits", N_("Rounds up, away from zero.")},
	[F_ROUNDDOWN] = {"number,digits", N_("Rounds down, towards zero.")},
	[F_TRUNC] = {"number,[digits]", N_("Cuts the decimals off.")},
	[F_INT] = {"number", N_("Rounds down to a whole number.")},
	[F_ABS] = {"number", N_("The number without its sign.")},
	[F_SQRT] = {"number", N_("The square root.")},
	[F_MOD] = {"number,divisor", N_("What's left over from a division.")},
	[F_QUOTIENT] = {"number,divisor", N_("The whole part of a division.")},
	[F_POWER] = {"number,power", N_("A number raised to a power.")},
	[F_EXP] = {"number", N_("e raised to a power.")},
	[F_LN] = {"number", N_("The natural logarithm.")},
	[F_LOG] = {"number,[base]", N_("The logarithm in a base (10 when there's none).")},
	[F_LOG10] = {"number", N_("The logarithm in base 10.")},
	[F_PI] = {"", N_("The number pi.")},
	[F_SIN] = {"angle", N_("The sine of an angle in radians.")},
	[F_COS] = {"angle", N_("The cosine of an angle in radians.")},
	[F_TAN] = {"angle", N_("The tangent of an angle in radians.")},
	[F_ASIN] = {"number", N_("The arcsine, in radians.")},
	[F_ACOS] = {"number", N_("The arccosine, in radians.")},
	[F_ATAN] = {"number", N_("The arctangent, in radians.")},
	[F_ATAN2] = {"x,y", N_("The angle from the x axis to a point, in radians.")},
	[F_SINH] = {"number", N_("The hyperbolic sine.")},
	[F_COSH] = {"number", N_("The hyperbolic cosine.")},
	[F_TANH] = {"number", N_("The hyperbolic tangent.")},
	[F_DEGREES] = {"angle", N_("Radians to degrees.")},
	[F_RADIANS] = {"angle", N_("Degrees to radians.")},
	[F_SIGN] = {"number", N_("1, 0 or -1: the number's sign.")},
	[F_CEILING] = {"number,multiple", N_("Rounds up to a multiple.")},
	[F_FLOOR] = {"number,multiple", N_("Rounds down to a multiple.")},
	[F_MROUND] = {"number,multiple", N_("Rounds to the nearest multiple.")},
	[F_EVEN] = {"number", N_("Rounds up to an even number.")},
	[F_ODD] = {"number", N_("Rounds up to an odd number.")},
	[F_FACT] = {"number", N_("The factorial.")},
	[F_COMBIN] = {"number,chosen", N_("How many ways there are to choose that many of them.")},
	[F_GCD] = {"number,[number]...", N_("The greatest common divisor.")},
	[F_LCM] = {"number,[number]...", N_("The least common multiple.")},
	[F_RAND] = {"", N_("A random number from 0 to 1.")},
	[F_RANDBETWEEN] = {"from,to", N_("A random whole number between two.")},
	[F_LEN] = {"text", N_("How many characters a text has.")},
	[F_LEFT] = {"text,[characters]", N_("A text's first characters.")},
	[F_RIGHT] = {"text,[characters]", N_("A text's last characters.")},
	[F_MID] = {"text,start,characters", N_("Characters from the middle of a text.")},
	[F_CONCATENATE] = {"text,[text]...", N_("Joins texts together.")},
	[F_CONCAT] = {"text,[text]...", N_("Joins texts, or a range's, together.")},
	[F_TEXTJOIN] = {"separator,skip empty,text,[text]...", N_("Joins texts with a separator between them.")},
	[F_UPPER] = {"text", N_("The text in capitals.")},
	[F_LOWER] = {"text", N_("The text in small letters.")},
	[F_PROPER] = {"text", N_("Each word with a capital first.")},
	[F_TRIM] = {"text", N_("The text without extra spaces.")},
	[F_CLEAN] = {"text", N_("The text without characters that don't print.")},
	[F_FIND] = {"find,text,[start]", N_("Where one text is within another; capitals matter.")},
	[F_SEARCH] = {"find,text,[start]", N_("Where one text is within another; capitals don't matter.")},
	[F_SUBSTITUTE] = {"text,find,new text,[which]", N_("Puts one text in place of another.")},
	[F_REPLACE] = {"text,start,characters,new text", N_("Puts a text in place of some characters.")},
	[F_REPT] = {"text,times", N_("Repeats a text.")},
	[F_TEXT] = {"value,format", N_("A number or date as text, in a format such as \"0.00\".")},
	[F_VALUE] = {"text", N_("A text that's a number, as a number.")},
	[F_EXACT] = {"text,text", N_("True when two texts are the same, capitals too.")},
	[F_CHAR] = {"number", N_("The character with that code.")},
	[F_CODE] = {"text", N_("The code of a text's first character.")},
	[F_UNICHAR] = {"number", N_("The Unicode character with that number.")},
	[F_UNICODE] = {"text", N_("The Unicode number of a text's first character.")},
	[F_T] = {"value", N_("The value when it's text, else nothing.")},
	[F_TODAY] = {"", N_("Today's date.")},
	[F_NOW] = {"", N_("The date and time now.")},
	[F_DATE] = {"year,month,day", N_("A date from its year, month and day.")},
	[F_TIME] = {"hour,minute,second", N_("A time from its hour, minute and second.")},
	[F_YEAR] = {"date", N_("A date's year.")},
	[F_MONTH] = {"date", N_("A date's month (1 to 12).")},
	[F_DAY] = {"date", N_("A date's day of the month.")},
	[F_HOUR] = {"time", N_("A time's hour.")},
	[F_MINUTE] = {"time", N_("A time's minute.")},
	[F_SECOND] = {"time", N_("A time's second.")},
	[F_WEEKDAY] = {"date,[first day]", N_("A date's day of the week; first day 1: Sunday is 1, 2: Monday is 1.")},
	[F_WEEKNUM] = {"date,[first day]", N_("The number of a date's week in the year.")},
	[F_ISOWEEKNUM] = {"date", N_("The number of a date's week, by the ISO standard.")},
	[F_EDATE] = {"date,months", N_("The same day, that many months on.")},
	[F_EOMONTH] = {"date,months", N_("The last day of the month, that many months on.")},
	[F_DAYS] = {"end date,start date", N_("How many days there are between two dates.")},
	[F_DAYS360] = {"start date,end date,[method]", N_("The days between two dates, in a year of 360.")},
	[F_DATEDIF] = {"start date,end date,unit", N_("The time between two dates, in \"Y\", \"M\" or \"D\".")},
	[F_DATEVALUE] = {"text", N_("A text that's a date, as a date.")},
	[F_TIMEVALUE] = {"text", N_("A text that's a time, as a time.")},
	[F_NETWORKDAYS] = {"start date,end date,[holidays]", N_("How many working days there are between two dates.")},
	[F_WORKDAY] = {"date,days,[holidays]", N_("The date that many working days on.")},
	[F_VLOOKUP] = {"look for,range,column,[near]", N_("Looks for a value in a range's first column and gives what's in another; near FALSE: only the same.")},
	[F_HLOOKUP] = {"look for,range,row,[near]", N_("Looks for a value in a range's first row and gives what's in another; near FALSE: only the same.")},
	[F_XLOOKUP] = {"look for,range,result range,[if none],[match],[order]", N_("Looks for a value in one range and gives what's beside it in another.")},
	[F_LOOKUP] = {"look for,range,[result range]", N_("Looks for a value in a range in order.")},
	[F_INDEX] = {"range,row,[column]", N_("What's at that row and column of a range.")},
	[F_MATCH] = {"look for,range,[match]", N_("Where a value is in a range; match 0: only the same.")},
	[F_ROW] = {"[cell]", N_("A cell's row number.")},
	[F_COLUMN] = {"[cell]", N_("A cell's column number.")},
	[F_ROWS] = {"range", N_("How many rows a range has.")},
	[F_COLUMNS] = {"range", N_("How many columns a range has.")},
	[F_OFFSET] = {"cell,rows,columns,[height],[width]", N_("The cells that many rows and columns away.")},
	[F_INDIRECT] = {"text,[A1 style]", N_("The cell or range that a text names.")},
	[F_ADDRESS] = {"row,column,[kind],[A1 style],[sheet]", N_("A cell's name, from its row and column.")},
	[F_HYPERLINK] = {"address,[text]", N_("A link to an address.")},
	[F_ISBLANK] = {"value", N_("True when the cell is empty.")},
	[F_ISNUMBER] = {"value", N_("True when it's a number.")},
	[F_ISTEXT] = {"value", N_("True when it's text.")},
	[F_ISNONTEXT] = {"value", N_("True when it isn't text.")},
	[F_ISLOGICAL] = {"value", N_("True when it's TRUE or FALSE.")},
	[F_ISERROR] = {"value", N_("True when it's any error.")},
	[F_ISERR] = {"value", N_("True when it's an error other than #N/A.")},
	[F_ISNA] = {"value", N_("True when it's #N/A.")},
	[F_ISEVEN] = {"number", N_("True when the number is even.")},
	[F_ISODD] = {"number", N_("True when the number is odd.")},
	[F_NA] = {"", N_("The error #N/A: not available.")},
	[F_N] = {"value", N_("The value as a number.")},
	[F_PMT] = {"rate,periods,present value,[future value],[at start]", N_("The payment of a loan each period.")},
	[F_PV] = {"rate,periods,payment,[future value],[at start]", N_("What a series of payments is worth today.")},
	[F_FV] = {"rate,periods,payment,[present value],[at start]", N_("What an investment will be worth.")},
	[F_NPER] = {"rate,payment,present value,[future value],[at start]", N_("How many periods it takes to pay a loan.")},
	[F_RATE] = {"periods,payment,present value,[future value],[at start],[guess]", N_("The interest rate per period.")},
	[F_IPMT] = {"rate,period,periods,present value,[future value],[at start]", N_("The interest in one period's payment.")},
	[F_PPMT] = {"rate,period,periods,present value,[future value],[at start]", N_("The part of one period's payment that pays the loan off.")},
	[F_NPV] = {"rate,value,[value]...", N_("What future amounts are worth today, at a rate.")},
	[F_IRR] = {"range,[guess]", N_("The rate of return of a series of amounts.")},
	[F_SLN] = {"cost,salvage,periods", N_("Depreciation each period, in a straight line.")},
	[F_EFFECT] = {"nominal rate,periods", N_("The effective yearly rate.")},
	[F_NOMINAL] = {"effective rate,periods", N_("The nominal yearly rate.")},
};

/* what's typed is within a function's brackets: which, and which of its arguments the caret's in */
static int within(int *arg)
{
	struct { int fn, arg; } in[64];
	int n = 0, text = 0;
	for (int i = 1; i < ed.caret; i++) {
		char c = ed.t[i];
		if (c == '"' || (c == '\'' && text != '"'))
			text = text == c ? 0 : text ? text : c;
		if (text)
			continue;
		if (c == '(' || c == '{') {
			int a = i;
			while (c == '(' && a > 1 && (strchr("._", ed.t[a - 1]) || (unsigned char)ed.t[a - 1] >= 0x80 || (ed.t[a - 1] >= '0' && ed.t[a - 1] <= '9') || ((ed.t[a - 1] | 32) >= 'a' && (ed.t[a - 1] | 32) <= 'z')))
				a--;
			if (n == 64)
				return -1;
			in[n].fn = a < i ? fn_find(ed.t + a, (size_t)(i - a)) : -1, in[n++].arg = 0;
		} else if ((c == ')' || c == '}') && n)
			n--;
		else if (c == loc_sep() && n)
			in[n - 1].arg++;
	}
	while (n && in[n - 1].fn < 0)   /* (brackets of its own within the argument) */
		n--;
	*arg = n ? in[n - 1].arg : 0;
	return n ? in[n - 1].fn : -1;
}

const char *fn_about(int fn) { return _(help[functions[fn].id].about); }

int fn_hint_draw(Surface *s, int x, int y)
{
	int arg, fn = within(&arg), n = 0, from[16], many = 0, bold = -1, more = 0;
	if (fn < 0 || !*help[functions[fn].id].args)
		return 0;
	char a[160], line[400], *w[16];
	snprintf(a, sizeof a, "%s", help[functions[fn].id].args);
	size_t l = strlen(a);
	if (l > 3 && !strcmp(a + l - 3, "..."))
		a[l - 3] = 0, more = 1;
	for (char *p = strtok(a, ","); p && n < 16; p = strtok(NULL, ","))
		w[n++] = p;
	if (more) {   /* (how many of them come over again: the one in brackets, or all after what comes first) */
		many = *w[n - 1] == '[' ? 1 : functions[fn].id == F_SWITCH ? 2 : functions[fn].id == F_SUMIFS || functions[fn].id == F_AVERAGEIFS || functions[fn].id == F_MAXIFS || functions[fn].id == F_MINIFS ? 2 : n;
		bold = arg < n ? arg : n - many + (arg - n) % many;
	} else
		bold = arg < n ? arg : -1;
	int at = snprintf(line, sizeof line, "%s(", fn_name(fn, D_LOCAL));
	for (int i = 0; i < n && at < (int)sizeof line - 64; i++) {
		char one[64];
		int can = *w[i] == '[';
		snprintf(one, sizeof one, "%.*s", (int)strlen(w[i]) - 2 * can, w[i] + can);
		from[i] = at;
		at += snprintf(line + at, sizeof line - (size_t)at, "%s%.60s%s%s", can ? "[" : "", _(one), can ? "]" : "", i < n - 1 ? "" : more ? "" : ")");
		w[i] = (char *)(intptr_t)at;   /* (where it ends) */
		if (i < n - 1)
			at += snprintf(line + at, sizeof line - (size_t)at, "%c ", loc_sep());
	}
	if (more)
		at += snprintf(line + at, sizeof line - (size_t)at, "%c ...)", loc_sep());
	BFont *f = ui_font(0), *b = ui_font(1);
	const char *t = fn_about(fn);
	int bf = bold >= 0 ? from[bold] : at, bz = bold >= 0 ? (int)(intptr_t)w[bold] : at;
	if (bz == at && line[at - 1] == ')')   /* (not its closing bracket) */
		bz--;
	int w0 = font_width(f, line, bf), w1 = font_width(b, line + bf, bz - bf), tw = w0 + w1 + font_width(f, line + bz, at - bz), dw = font_width(f, t, -1);
	int bw = (tw > dw ? tw : dw) + 12, right = grid->x + grid->w - 18;
	bw = bw > grid->w - 30 ? grid->w - 30 : bw;
	x = x + bw > right ? right - bw : x;
	y = y + 34 > grid->y + grid->h - 24 ? y - 62 : y;
	fill(s->pm, x, y, bw, 34, C_TEXT), fill(s->pm, x + 1, y + 1, bw - 2, 32, (RGB){255, 255, 225});
	font_draw(f, s, x + 6, y + 13, C_TEXT, line, bf), font_draw(b, s, x + 6 + w0, y + 13, C_TEXT, line + bf, bz - bf), font_draw(f, s, x + 6 + w0 + w1, y + 13, C_TEXT, line + bz, at - bz);
	font_draw_fit(f, s, x + 6, y + 28, bw - 12, C_GRAYTEXT, t);
	return 1;
}
