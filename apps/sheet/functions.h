/* The functions: X(what does the work, its name, its name in Portuguese, fewest and most arguments, what each wants, its
 * group, FN_ flags, its arguments as shown while it's typed). What an argument wants: s one value, a anything (a range
 * as it is), r a range or a cell; the last stands for the rest. */
#ifndef SHEET_FUNCTIONS_H
#define SHEET_FUNCTIONS_H
#define FN_X 1     /* (.xlsx writes it _xlfn.NAME) */
#define FN_M 2     /* (.ods writes it COM.MICROSOFT.NAME) */
#define FN_V 4     /* (worked out each time) */
#define FN_A 8     /* (its arguments worked out for each cell of a range: SUMPRODUCT, LOOKUP) */
enum { G_MATH, G_STAT, G_LOGIC, G_TEXT, G_DATE, G_LOOK, G_FIN, G_INFO };
#define FUNCTIONS \
X(SUM, "SUM", "SOMA", 1, 255, "a", G_MATH, 0) \
X(AVERAGE, "AVERAGE", "MÉDIA", 1, 255, "a", G_STAT, 0) \
X(MIN, "MIN", "MÍNIMO", 1, 255, "a", G_STAT, 0) \
X(MAX, "MAX", "MÁXIMO", 1, 255, "a", G_STAT, 0) \
X(COUNT, "COUNT", "CONT.NÚM", 1, 255, "a", G_STAT, 0) \
X(COUNTA, "COUNTA", "CONT.VALORES", 1, 255, "a", G_STAT, 0) \
X(IF, "IF", "SE", 2, 3, "saa", G_LOGIC, 0) \
X(PRODUCT, "PRODUCT", "MULT", 1, 255, "a", G_MATH, 0) \
X(SUMSQ, "SUMSQ", "SOMAQUAD", 1, 255, "a", G_MATH, 0) \
X(STDEV, "STDEV", "DESVPAD", 1, 255, "a", G_STAT, 0) \
X(STDEVP, "STDEVP", "DESVPADP", 1, 255, "a", G_STAT, 0) \
X(VAR, "VAR", "VAR", 1, 255, "a", G_STAT, 0) \
X(VARP, "VARP", "VARP", 1, 255, "a", G_STAT, 0) \
X(STDEV, "STDEV.S", "DESVPAD.A", 1, 255, "a", G_STAT, 3) \
X(STDEVP, "STDEV.P", "DESVPAD.P", 1, 255, "a", G_STAT, 3) \
X(VAR, "VAR.S", "VAR.A", 1, 255, "a", G_STAT, 3) \
X(VARP, "VAR.P", "VAR.P", 1, 255, "a", G_STAT, 3) \
X(MEDIAN, "MEDIAN", "MED", 1, 255, "a", G_STAT, 0) \
X(MODE, "MODE", "MODO", 1, 255, "a", G_STAT, 0) \
X(MODE, "MODE.SNGL", "MODO.ÚNICO", 1, 255, "a", G_STAT, 3) \
X(LARGE, "LARGE", "MAIOR", 2, 2, "as", G_STAT, 0) \
X(SMALL, "SMALL", "MENOR", 2, 2, "as", G_STAT, 0) \
X(RANK, "RANK", "ORDEM", 2, 3, "sas", G_STAT, 0) \
X(RANK, "RANK.EQ", "ORDEM.EQ", 2, 3, "sas", G_STAT, 3) \
X(PERCENTILE, "PERCENTILE", "PERCENTIL", 2, 2, "as", G_STAT, 0) \
X(PERCENTILE, "PERCENTILE.INC", "PERCENTIL.INC", 2, 2, "as", G_STAT, 3) \
X(QUARTILE, "QUARTILE", "QUARTIL", 2, 2, "as", G_STAT, 0) \
X(QUARTILE, "QUARTILE.INC", "QUARTIL.INC", 2, 2, "as", G_STAT, 3) \
X(COUNTBLANK, "COUNTBLANK", "CONTAR.VAZIO", 1, 1, "r", G_STAT, 0) \
X(CORREL, "CORREL", "CORREL", 2, 2, "a", G_STAT, 0) \
X(SLOPE, "SLOPE", "INCLINAÇÃO", 2, 2, "a", G_STAT, 0) \
X(INTERCEPT, "INTERCEPT", "INTERCEPÇÃO", 2, 2, "a", G_STAT, 0) \
X(GEOMEAN, "GEOMEAN", "MÉDIA.GEOMÉTRICA", 1, 255, "a", G_STAT, 0) \
X(SUBTOTAL, "SUBTOTAL", "SUBTOTAL", 2, 255, "sr", G_MATH, 0) \
X(SUMPRODUCT, "SUMPRODUCT", "SOMARPRODUTO", 1, 255, "a", G_MATH, FN_A) \
X(SUMIF, "SUMIF", "SOMASE", 2, 3, "rsr", G_MATH, 0) \
X(COUNTIF, "COUNTIF", "CONT.SE", 2, 2, "rs", G_STAT, 0) \
X(AVERAGEIF, "AVERAGEIF", "MÉDIASE", 2, 3, "rsr", G_STAT, 0) \
X(SUMIFS, "SUMIFS", "SOMASES", 3, 255, "r%", G_MATH, 0) \
X(COUNTIFS, "COUNTIFS", "CONT.SES", 2, 254, "%", G_STAT, 0) \
X(AVERAGEIFS, "AVERAGEIFS", "MÉDIASES", 3, 255, "r%", G_STAT, 0) \
X(MAXIFS, "MAXIFS", "MÁXIMOSES", 3, 255, "r%", G_STAT, 3) \
X(MINIFS, "MINIFS", "MÍNIMOSES", 3, 255, "r%", G_STAT, 3) \
X(IFERROR, "IFERROR", "SEERRO", 2, 2, "s", G_LOGIC, 0) \
X(IFNA, "IFNA", "SENÃODISP", 2, 2, "s", G_LOGIC, FN_X) \
X(IFS, "IFS", "SES", 2, 254, "s", G_LOGIC, 3) \
X(SWITCH, "SWITCH", "PARÂMETRO", 3, 254, "s", G_LOGIC, 3) \
X(CHOOSE, "CHOOSE", "ESCOLHER", 2, 255, "sa", G_LOOK, 0) \
X(AND, "AND", "E", 1, 255, "a", G_LOGIC, 0) \
X(OR, "OR", "OU", 1, 255, "a", G_LOGIC, 0) \
X(XOR, "XOR", "XOR", 1, 255, "a", G_LOGIC, FN_X) \
X(NOT, "NOT", "NÃO", 1, 1, "s", G_LOGIC, 0) \
X(TRUE, "TRUE", "VERDADEIRO", 0, 0, "s", G_LOGIC, 0) \
X(FALSE, "FALSE", "FALSO", 0, 0, "s", G_LOGIC, 0) \
X(ROUND, "ROUND", "ARRED", 2, 2, "s", G_MATH, 0) \
X(ROUNDUP, "ROUNDUP", "ARREDONDAR.PARA.CIMA", 2, 2, "s", G_MATH, 0) \
X(ROUNDDOWN, "ROUNDDOWN", "ARREDONDAR.PARA.BAIXO", 2, 2, "s", G_MATH, 0) \
X(TRUNC, "TRUNC", "TRUNCAR", 1, 2, "s", G_MATH, 0) \
X(INT, "INT", "INT", 1, 1, "s", G_MATH, 0) \
X(ABS, "ABS", "ABS", 1, 1, "s", G_MATH, 0) \
X(SQRT, "SQRT", "RAIZ", 1, 1, "s", G_MATH, 0) \
X(MOD, "MOD", "MOD", 2, 2, "s", G_MATH, 0) \
X(QUOTIENT, "QUOTIENT", "QUOCIENTE", 2, 2, "s", G_MATH, 0) \
X(POWER, "POWER", "POTÊNCIA", 2, 2, "s", G_MATH, 0) \
X(EXP, "EXP", "EXP", 1, 1, "s", G_MATH, 0) \
X(LN, "LN", "LN", 1, 1, "s", G_MATH, 0) \
X(LOG, "LOG", "LOG", 1, 2, "s", G_MATH, 0) \
X(LOG10, "LOG10", "LOG10", 1, 1, "s", G_MATH, 0) \
X(PI, "PI", "PI", 0, 0, "s", G_MATH, 0) \
X(SIN, "SIN", "SEN", 1, 1, "s", G_MATH, 0) \
X(COS, "COS", "COS", 1, 1, "s", G_MATH, 0) \
X(TAN, "TAN", "TAN", 1, 1, "s", G_MATH, 0) \
X(ASIN, "ASIN", "ASEN", 1, 1, "s", G_MATH, 0) \
X(ACOS, "ACOS", "ACOS", 1, 1, "s", G_MATH, 0) \
X(ATAN, "ATAN", "ATAN", 1, 1, "s", G_MATH, 0) \
X(ATAN2, "ATAN2", "ATAN2", 2, 2, "s", G_MATH, 0) \
X(SINH, "SINH", "SENH", 1, 1, "s", G_MATH, 0) \
X(COSH, "COSH", "COSH", 1, 1, "s", G_MATH, 0) \
X(TANH, "TANH", "TANH", 1, 1, "s", G_MATH, 0) \
X(DEGREES, "DEGREES", "GRAUS", 1, 1, "s", G_MATH, 0) \
X(RADIANS, "RADIANS", "RADIANOS", 1, 1, "s", G_MATH, 0) \
X(SIGN, "SIGN", "SINAL", 1, 1, "s", G_MATH, 0) \
X(CEILING, "CEILING", "TETO", 2, 2, "s", G_MATH, FN_M) \
X(FLOOR, "FLOOR", "ARREDMULTB", 2, 2, "s", G_MATH, FN_M) \
X(MROUND, "MROUND", "MARRED", 2, 2, "s", G_MATH, 0) \
X(EVEN, "EVEN", "PAR", 1, 1, "s", G_MATH, 0) \
X(ODD, "ODD", "ÍMPAR", 1, 1, "s", G_MATH, 0) \
X(FACT, "FACT", "FATORIAL", 1, 1, "s", G_MATH, 0) \
X(COMBIN, "COMBIN", "COMBIN", 2, 2, "s", G_MATH, 0) \
X(GCD, "GCD", "MDC", 1, 255, "a", G_MATH, 0) \
X(LCM, "LCM", "MMC", 1, 255, "a", G_MATH, 0) \
X(RAND, "RAND", "ALEATÓRIO", 0, 0, "s", G_MATH, FN_V) \
X(RANDBETWEEN, "RANDBETWEEN", "ALEATÓRIOENTRE", 2, 2, "s", G_MATH, FN_V) \
X(LEN, "LEN", "NÚM.CARACT", 1, 1, "s", G_TEXT, 0) \
X(LEFT, "LEFT", "ESQUERDA", 1, 2, "s", G_TEXT, 0) \
X(RIGHT, "RIGHT", "DIREITA", 1, 2, "s", G_TEXT, 0) \
X(MID, "MID", "EXT.TEXTO", 3, 3, "s", G_TEXT, 0) \
X(CONCATENATE, "CONCATENATE", "CONCATENAR", 1, 255, "s", G_TEXT, 0) \
X(CONCAT, "CONCAT", "CONCAT", 1, 255, "a", G_TEXT, 3) \
X(TEXTJOIN, "TEXTJOIN", "UNIRTEXTO", 3, 255, "ssa", G_TEXT, 3) \
X(UPPER, "UPPER", "MAIÚSCULA", 1, 1, "s", G_TEXT, 0) \
X(LOWER, "LOWER", "MINÚSCULA", 1, 1, "s", G_TEXT, 0) \
X(PROPER, "PROPER", "PRI.MAIÚSCULA", 1, 1, "s", G_TEXT, 0) \
X(TRIM, "TRIM", "ARRUMAR", 1, 1, "s", G_TEXT, 0) \
X(CLEAN, "CLEAN", "TIRAR", 1, 1, "s", G_TEXT, 0) \
X(FIND, "FIND", "PROCURAR", 2, 3, "s", G_TEXT, 0) \
X(SEARCH, "SEARCH", "LOCALIZAR", 2, 3, "s", G_TEXT, 0) \
X(SUBSTITUTE, "SUBSTITUTE", "SUBSTITUIR", 3, 4, "s", G_TEXT, 0) \
X(REPLACE, "REPLACE", "MUDAR", 4, 4, "s", G_TEXT, 0) \
X(REPT, "REPT", "REPT", 2, 2, "s", G_TEXT, 0) \
X(TEXT, "TEXT", "TEXTO", 2, 2, "s", G_TEXT, 0) \
X(VALUE, "VALUE", "VALOR", 1, 1, "s", G_TEXT, 0) \
X(EXACT, "EXACT", "EXATO", 2, 2, "s", G_TEXT, 0) \
X(CHAR, "CHAR", "CARACT", 1, 1, "s", G_TEXT, 0) \
X(CODE, "CODE", "CÓDIGO", 1, 1, "s", G_TEXT, 0) \
X(UNICHAR, "UNICHAR", "CARACTUNI", 1, 1, "s", G_TEXT, FN_X) \
X(UNICODE, "UNICODE", "UNICODE", 1, 1, "s", G_TEXT, FN_X) \
X(T, "T", "T", 1, 1, "s", G_TEXT, 0) \
X(TODAY, "TODAY", "HOJE", 0, 0, "s", G_DATE, FN_V) \
X(NOW, "NOW", "AGORA", 0, 0, "s", G_DATE, FN_V) \
X(DATE, "DATE", "DATA", 3, 3, "s", G_DATE, 0) \
X(TIME, "TIME", "TEMPO", 3, 3, "s", G_DATE, 0) \
X(YEAR, "YEAR", "ANO", 1, 1, "s", G_DATE, 0) \
X(MONTH, "MONTH", "MÊS", 1, 1, "s", G_DATE, 0) \
X(DAY, "DAY", "DIA", 1, 1, "s", G_DATE, 0) \
X(HOUR, "HOUR", "HORA", 1, 1, "s", G_DATE, 0) \
X(MINUTE, "MINUTE", "MINUTO", 1, 1, "s", G_DATE, 0) \
X(SECOND, "SECOND", "SEGUNDO", 1, 1, "s", G_DATE, 0) \
X(WEEKDAY, "WEEKDAY", "DIA.DA.SEMANA", 1, 2, "s", G_DATE, 0) \
X(WEEKNUM, "WEEKNUM", "NÚMSEMANA", 1, 2, "s", G_DATE, 0) \
X(ISOWEEKNUM, "ISOWEEKNUM", "NÚMSEMANAISO", 1, 1, "s", G_DATE, FN_X) \
X(EDATE, "EDATE", "DATAM", 2, 2, "s", G_DATE, 0) \
X(EOMONTH, "EOMONTH", "FIMMÊS", 2, 2, "s", G_DATE, 0) \
X(DAYS, "DAYS", "DIAS", 2, 2, "s", G_DATE, FN_X) \
X(DAYS360, "DAYS360", "DIAS360", 2, 3, "s", G_DATE, 0) \
X(DATEDIF, "DATEDIF", "DATADIF", 3, 3, "s", G_DATE, 0) \
X(DATEVALUE, "DATEVALUE", "DATA.VALOR", 1, 1, "s", G_DATE, 0) \
X(TIMEVALUE, "TIMEVALUE", "VALOR.TEMPO", 1, 1, "s", G_DATE, 0) \
X(NETWORKDAYS, "NETWORKDAYS", "DIATRABALHOTOTAL", 2, 3, "ssa", G_DATE, 0) \
X(WORKDAY, "WORKDAY", "DIATRABALHO", 2, 3, "ssa", G_DATE, 0) \
X(VLOOKUP, "VLOOKUP", "PROCV", 3, 4, "sas", G_LOOK, 0) \
X(HLOOKUP, "HLOOKUP", "PROCH", 3, 4, "sas", G_LOOK, 0) \
X(XLOOKUP, "XLOOKUP", "PROCX", 3, 6, "saas", G_LOOK, 3) \
X(LOOKUP, "LOOKUP", "PROC", 2, 3, "sa", G_LOOK, FN_A) \
X(INDEX, "INDEX", "ÍNDICE", 2, 3, "as", G_LOOK, 0) \
X(MATCH, "MATCH", "CORRESP", 2, 3, "sas", G_LOOK, 0) \
X(ROW, "ROW", "LIN", 0, 1, "r", G_LOOK, 0) \
X(COLUMN, "COLUMN", "COL", 0, 1, "r", G_LOOK, 0) \
X(ROWS, "ROWS", "LINS", 1, 1, "a", G_LOOK, 0) \
X(COLUMNS, "COLUMNS", "COLS", 1, 1, "a", G_LOOK, 0) \
X(OFFSET, "OFFSET", "DESLOC", 3, 5, "rs", G_LOOK, FN_V) \
X(INDIRECT, "INDIRECT", "INDIRETO", 1, 2, "s", G_LOOK, FN_V) \
X(ADDRESS, "ADDRESS", "ENDEREÇO", 2, 5, "s", G_LOOK, 0) \
X(HYPERLINK, "HYPERLINK", "HIPERLINK", 1, 2, "s", G_LOOK, 0) \
X(ISBLANK, "ISBLANK", "ÉCÉL.VAZIA", 1, 1, "s", G_INFO, 0) \
X(ISNUMBER, "ISNUMBER", "ÉNÚM", 1, 1, "s", G_INFO, 0) \
X(ISTEXT, "ISTEXT", "ÉTEXTO", 1, 1, "s", G_INFO, 0) \
X(ISNONTEXT, "ISNONTEXT", "É.NÃO.TEXTO", 1, 1, "s", G_INFO, 0) \
X(ISLOGICAL, "ISLOGICAL", "ÉLÓGICO", 1, 1, "s", G_INFO, 0) \
X(ISERROR, "ISERROR", "ÉERROS", 1, 1, "s", G_INFO, 0) \
X(ISERR, "ISERR", "ÉERRO", 1, 1, "s", G_INFO, 0) \
X(ISNA, "ISNA", "É.NÃO.DISP", 1, 1, "s", G_INFO, 0) \
X(ISEVEN, "ISEVEN", "ÉPAR", 1, 1, "s", G_INFO, 0) \
X(ISODD, "ISODD", "ÉIMPAR", 1, 1, "s", G_INFO, 0) \
X(NA, "NA", "NÃO.DISP", 0, 0, "s", G_INFO, 0) \
X(N, "N", "N", 1, 1, "s", G_INFO, 0) \
X(PMT, "PMT", "PGTO", 3, 5, "s", G_FIN, 0) \
X(PV, "PV", "VP", 3, 5, "s", G_FIN, 0) \
X(FV, "FV", "VF", 3, 5, "s", G_FIN, 0) \
X(NPER, "NPER", "NPER", 3, 5, "s", G_FIN, 0) \
X(RATE, "RATE", "TAXA", 3, 6, "s", G_FIN, 0) \
X(IPMT, "IPMT", "IPGTO", 4, 6, "s", G_FIN, 0) \
X(PPMT, "PPMT", "PPGTO", 4, 6, "s", G_FIN, 0) \
X(NPV, "NPV", "VPL", 2, 255, "sa", G_FIN, 0) \
X(IRR, "IRR", "TIR", 1, 2, "as", G_FIN, 0) \
X(SLN, "SLN", "DPD", 3, 3, "s", G_FIN, 0) \
X(EFFECT, "EFFECT", "EFETIVA", 2, 2, "s", G_FIN, 0) \
X(NOMINAL, "NOMINAL", "NOMINAL", 2, 2, "s", G_FIN, 0)

/* what does the work (more than one name may: STDEV.S is STDEV) */
enum { F_SUM, F_AVERAGE, F_MIN, F_MAX, F_COUNT, F_COUNTA, F_IF, F_PRODUCT, F_SUMSQ, F_STDEV, F_STDEVP, F_VAR, F_VARP, F_MEDIAN, F_MODE,
       F_LARGE, F_SMALL, F_RANK, F_PERCENTILE, F_QUARTILE, F_COUNTBLANK, F_CORREL, F_SLOPE, F_INTERCEPT, F_GEOMEAN, F_SUBTOTAL,
       F_SUMPRODUCT, F_SUMIF, F_COUNTIF, F_AVERAGEIF, F_SUMIFS, F_COUNTIFS, F_AVERAGEIFS, F_MAXIFS, F_MINIFS, F_IFERROR, F_IFNA, F_IFS,
       F_SWITCH, F_CHOOSE, F_AND, F_OR, F_XOR, F_NOT, F_TRUE, F_FALSE, F_ROUND, F_ROUNDUP, F_ROUNDDOWN, F_TRUNC, F_INT, F_ABS, F_SQRT,
       F_MOD, F_QUOTIENT, F_POWER, F_EXP, F_LN, F_LOG, F_LOG10, F_PI, F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_ATAN2, F_SINH,
       F_COSH, F_TANH, F_DEGREES, F_RADIANS, F_SIGN, F_CEILING, F_FLOOR, F_MROUND, F_EVEN, F_ODD, F_FACT, F_COMBIN, F_GCD, F_LCM, F_RAND,
       F_RANDBETWEEN, F_LEN, F_LEFT, F_RIGHT, F_MID, F_CONCATENATE, F_CONCAT, F_TEXTJOIN, F_UPPER, F_LOWER, F_PROPER, F_TRIM, F_CLEAN,
       F_FIND, F_SEARCH, F_SUBSTITUTE, F_REPLACE, F_REPT, F_TEXT, F_VALUE, F_EXACT, F_CHAR, F_CODE, F_UNICHAR, F_UNICODE, F_T, F_TODAY,
       F_NOW, F_DATE, F_TIME, F_YEAR, F_MONTH, F_DAY, F_HOUR, F_MINUTE, F_SECOND, F_WEEKDAY, F_WEEKNUM, F_ISOWEEKNUM, F_EDATE, F_EOMONTH,
       F_DAYS, F_DAYS360, F_DATEDIF, F_DATEVALUE, F_TIMEVALUE, F_NETWORKDAYS, F_WORKDAY, F_VLOOKUP, F_HLOOKUP, F_XLOOKUP, F_LOOKUP,
       F_INDEX, F_MATCH, F_ROW, F_COLUMN, F_ROWS, F_COLUMNS, F_OFFSET, F_INDIRECT, F_ADDRESS, F_HYPERLINK, F_ISBLANK, F_ISNUMBER, F_ISTEXT,
       F_ISNONTEXT, F_ISLOGICAL, F_ISERROR, F_ISERR, F_ISNA, F_ISEVEN, F_ISODD, F_NA, F_N, F_PMT, F_PV, F_FV, F_NPER, F_RATE, F_IPMT,
       F_PPMT, F_NPV, F_IRR, F_SLN, F_EFFECT, F_NOMINAL };
#define NOFN 255   /* (a call to one there isn't: #NAME?) */
#endif
