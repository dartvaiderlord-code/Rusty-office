"""Small, deterministic Excel formula regression suite.

Inputs and expected values are independent of the Rust engine. Check both the
persisted formula and the cached value read by an independent implementation.
"""
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

import openpyxl

CASES = [
    ("SUM(A1:A5)", 15),
    ("AVERAGE(A1:A5)", 3),
    ("MIN(A1:A5)", 1),
    ("MAX(A1:A5)", 5),
    ("MEDIAN(A1:A5)", 3),
    ("LARGE(A1:A5,2)", 4),
    ("SMALL(A1:A5,2)", 2),
    ("COUNT(A1:B5)", 5),
    ("COUNTA(A1:B5)", 10),
    ("COUNTBLANK(A1:A7)", 2),
    ('COUNTIF(A1:A5,">=3")', 3),
    ('SUMIF(B1:B5,"а",A1:A5)', 9),
    ('SUMIFS(A1:A5,B1:B5,"а",A1:A5,">1")', 8),
    ('COUNTIFS(B1:B5,"а",A1:A5,"<5")', 2),
    ('AVERAGEIF(B1:B5,"б",A1:A5)', 3),
    ("SUMPRODUCT(A1:A5,A1:A5)", 55),
    ("PRODUCT(A1:A5)", 120),
    ("SUBTOTAL(9,A1:A5)", 15),
    ("STDEV(A1:A5)", math.sqrt(2.5)),
    ("VAR(A1:A5)", 2.5),
    ("ROUND(-2.5,0)", -3),
    ("ROUNDUP(-1.11,1)", -1.2),
    ("ROUNDDOWN(2.39,1)", 2.3),
    ("MOD(-7,3)", 2),
    ("ABS(-8)", 8),
    ("INT(-1.5)", -2),
    ("POWER(2,8)", 256),
    ("SQRT(81)", 9),
    ("LOG10(1000)", 3),
    ("PI()", math.pi),
    ("SIN(PI()/2)", 1),
    ("COS(PI())", -1),
    ("FACT(6)", 720),
    ("COMBIN(5,2)", 10),
    ('IF(A1=1,"да","нет")', "да"),
    ('IFERROR(1/0,"ошибка")', "ошибка"),
    ("AND(A1>0,A5<9)", True),
    ("OR(FALSE,A1<0)", False),
    ("NOT(A1=1)", False),
    ("ISBLANK(A9)", True),
    ("ISNUMBER(A1)", True),
    ("ISTEXT(B1)", True),
    ("ISERROR(1/0)", True),
    ("INDEX(B1:B5,2)", "б"),
    ("MATCH(3,A1:A5,0)", 3),
    ("VLOOKUP(4,A1:B5,2,FALSE)", "б"),
    ("HLOOKUP(1,A1:B5,4,FALSE)", 4),
    ("CHOOSE(2,3,7,9)", 7),
    ("ROWS(A1:B5)", 5),
    ("COLUMNS(A1:B5)", 2),
    ('CONCATENATE("Счёт ","№",5)', "Счёт №5"),
    ('LEFT("Альт",2)', "Ал"),
    ('RIGHT("Альт",2)', "ьт"),
    ('MID("Москва",2,3)', "оск"),
    ('LEN("Тула")', 4),
    ('TRIM("   A   B   ")', "A B"),
    ('LOWER("TEST")', "test"),
    ('UPPER("test")', "TEST"),
    ('SUBSTITUTE("101","1","2")', "202"),
    ('REPLACE("1234",2,2,"A")', "1A4"),
    ('FIND("b","abc")', 2),
    ('SEARCH("B","abc")', 2),
    ("DATE(2024,1,1)", 45292),
    ("YEAR(DATE(2024,12,31))", 2024),
    ("MONTH(DATE(2024,3,1)-1)", 2),
    ("DAY(DATE(2024,3,1)-1)", 29),
    ("HOUR(TIME(13,20,45))", 13),
    ("MINUTE(TIME(13,20,45))", 20),
    ("SECOND(TIME(13,20,45))", 45),
    ("WEEKDAY(DATE(2024,1,1),2)", 1),
    ("NETWORKDAYS(DATE(2024,1,1),DATE(2024,1,7))", 5),
    ("PMT(0,12,1200)", -100),
    ("FV(0.1,2,0,-100)", 121),
    ("PV(0.1,2,0,-121)", 100),
    ("NPV(0.1,110,121)", 200),
    ("1/0", "#DIV/0!"),
    ("SQRT(-1)", "#NUM!"),
    ("NA()", "#N/A"),
    ("'Другой лист'!$A$1+A5", 47),
    ('_xlfn.XLOOKUP(4,A1:A5,B1:B5)', 'б'),
    ('_xlfn.XMATCH(3,A1:A5)', 3),
    ('_xlfn.IFS(A1=1,7,TRUE,9)', 7),
    ('_xlfn.SWITCH(A1,1,"да","нет")', 'да'),
    ('_xlfn.MAXIFS(A1:A5,B1:B5,"а")', 5),
    ('_xlfn.MINIFS(A1:A5,B1:B5,"б")', 2),
    ('_xlfn.LET(x,7,x*2)', 14),
    ('_xlfn.TEXTJOIN("-",TRUE,A1:A3)', '1-2-3'),
    ('_xlfn.CONCAT(B1:B3)', 'аба'),
    ('_xlfn.TEXTBEFORE("a/b","/")', 'a'),
    ('_xlfn.TEXTAFTER("a/b","/")', 'b'),
    ('_xlfn.IFNA(NA(),5)', 5),
    ('_xlfn.STDEV.S(A1:A5)', 1.5811388300841898),
    ('_xlfn.VAR.S(A1:A5)', 2.5),
    ('_xlfn.XOR(TRUE,TRUE)', False),
    ('_xlfn.ISFORMULA(C1)', True),
    ('_xlfn.FORMULATEXT(C1)', '=SUM(A1:A5)'),
    ('_xlfn.DAYS(DATE(2024,3,1),DATE(2024,2,28))', 2),
    ('_xlfn.ISOWEEKNUM(DATE(2024,1,1))', 1),
    ('_xlfn.UNICHAR(1071)', 'Я'),
    ('_xlfn.UNICODE("Я")', 1071),
    # More operators, date boundaries, text and engineering/statistics cases.
    ("2+3*4", 14),
    ("(2+3)*4", 20),
    ("2^3^2", 64),
    ("-2^2", 4),
    ("125*8%", 10),
    ("1=1", True),
    ("1<>2", True),
    ('"a"="A"', True),
    ('"A"&1&"B"', "A1B"),
    ("$A$2+A3", 5),
    ("SUM(A1:A5,A1,2)", 18),
    ("SUMSQ(A1:A5)", 55),
    ("SUMX2MY2(A1:A5,A1:A5)", 0),
    ("SUMX2PY2(A1:A5,A1:A5)", 110),
    ("SUMXMY2(A1:A5,A1:A5)", 0),
    ('SUMIF(A1:A5,">2")', 12),
    ('COUNTIF(B1:B5,"?")', 5),
    ("_xlfn.AGGREGATE(9,4,A1:A5)", 15),
    ("SUBTOTAL(101,A1:A5)", 3),
    ("SUBTOTAL(109,A1:A5)", 15),
    ("DEVSQ(A1:A5)", 10),
    ("AVEDEV(A1:A5)", 1.2),
    ("CORREL(A1:A5,A1:A5)", 1),
    ("SLOPE(A1:A5,A1:A5)", 1),
    ("INTERCEPT(A1:A5,A1:A5)", 0),
    ("RANK(4,A1:A5)", 2),
    ("PERCENTILE(A1:A5,0.75)", 4),
    ("QUARTILE(A1:A5,1)", 2),
    ("STDEVP(A1:A5)", math.sqrt(2)),
    ("VARP(A1:A5)", 2),
    ("_xlfn.RANK.EQ(4,A1:A5)", 2),
    ("_xlfn.PERCENTILE.INC(A1:A5,0.5)", 3),
    ("SIGN(-15)", -1),
    ("TRUNC(-9.8)", -9),
    ("ODD(-2)", -3),
    ("EVEN(3)", 4),
    ("MROUND(10,3)", 9),
    ("CEILING(5.3,2)", 6),
    ("FLOOR(5.3,2)", 4),
    ("QUOTIENT(-10,3)", -3),
    ("MOD(4,-3)", -2),
    ("GCD(18,24)", 6),
    ("LCM(3,4,6)", 12),
    ("EXP(1)", math.e),
    ("LN(EXP(2))", 2),
    ("LOG(16,2)", 4),
    ("RADIANS(180)", math.pi),
    ("DEGREES(PI()/2)", 90),
    ("TAN(PI()/4)", 1),
    ("ASIN(1)", math.pi/2),
    ("ACOS(-1)", math.pi),
    ("ATAN(1)", math.pi/4),
    ("SINH(0)", 0),
    ("COSH(0)", 1),
    ("FACTDOUBLE(7)", 105),
    ('ROMAN(2024)', 'MMXXIV'),
    ('DEC2BIN(10)', '1010'),
    ('BIN2DEC("1010")', 10),
    ('HEX2DEC("FF")', 255),
    ('DEC2HEX(255)', 'FF'),
    ('EXACT("A","a")', False),
    ('PROPER("the OFFICE")', "The Office"),
    ('REPT("x",4)', "xxxx"),
    ('CLEAN("ab"&CHAR(9)&"cd")', "abcd"),
    ('CODE("A")', 65),
    ('CHAR(65)', "A"),
    ('VALUE("123")', 123),
    ('T("row")', "row"),
    ('N(TRUE)', 1),
    ('TYPE("test")', 2),
    ("ISERR(NA())", False),
    ("ISNA(NA())", True),
    ('ISNONTEXT(5)', True),
    ('ISLOGICAL(FALSE)', True),
    ('ISODD(3)', True),
    ('ISEVEN(4)', True),
    ('IF(FALSE,1/0,7)', 7),
    ('IFERROR(42,1/0)', 42),
    ('_xlfn.IFNA(4,5)', 4),
    ('ERROR.TYPE(1/0)', 2),
    ('ADDRESS(5,28)', '$AB$5'),
    ('COLUMN(B2)', 2),
    ('ROW(A5)', 5),
    ('INDEX(A1:B5,2,2)', "б"),
    ('MATCH(3.1,A1:A5,1)', 3),
    ('LOOKUP(4,A1:A5,B1:B5)', 'б'),
    ('_xlfn.XLOOKUP(9,A1:A5,B1:B5,"нет")', 'нет'),
    ('DATE(1900,3,1)', 61),
    ('DATE(2000,1,1)', 36526),
    ('DATE(2023,14,29)', 45351),
    ('DAY(EOMONTH(DATE(2024,2,1),0))', 29),
    ('MONTH(EDATE(DATE(2024,1,31),1))', 2),
    ('YEAR(DATE(2024,1,0))', 2023),
    ('DAY(WORKDAY(DATE(2024,1,5),1))', 8),
    ('TIME(12,0,0)', 0.5),
    ('WEEKNUM(DATE(2024,1,1),2)', 1),
    ('DAYS360(DATE(2024,1,1),DATE(2024,7,1))', 180),
    ('SLN(1000,100,3)', 300),
    ('NPER(0,-100,1000)', 10),
    ('SYD(1000,100,3,1)', 450),
]


def equal(actual, expected):
    if type(expected) in (float, int):
        return type(actual) in (float, int) and math.isclose(actual, expected, abs_tol=1e-10)
    return type(actual) is type(expected) and actual == expected


def main(binary):
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "source.xlsx"
        output = Path(tmp) / "calculated.xlsx"
        wb = openpyxl.Workbook()
        wb.active.title = "Данные"
        for i in range(1, 6):
            wb.active.append([i, "а" if i % 2 else "б"])
        wb.create_sheet("Другой лист")["A1"] = 42
        wb.save(source)
        request = {"op": "excel", "edits": [{"sheet": "Данные", "at": "C1",
                   "values": [[{"formula": "=" + expr}] for expr, _ in CASES]}]}
        result = subprocess.run([binary, "edit", source, output, "-"], check=True,
                                input=json.dumps(request).encode(), stdout=subprocess.PIPE)
        report = json.loads(result.stdout)["result"]
        assert report["formulas"] == len(CASES), report
        formulas = openpyxl.load_workbook(output).active
        values = openpyxl.load_workbook(output, data_only=True).active
        failures = []
        for i, (expr, expected) in enumerate(CASES, 1):
            formula = formulas.cell(i, 3).value
            actual = values.cell(i, 3).value
            if formula != "=" + expr or not equal(actual, expected):
                failures.append((expr, formula, expected, actual))
        print(f"{len(CASES)-len(failures)}/{len(CASES)} formula cases OK")
        if failures:
            raise SystemExit(failures)


if __name__ == "__main__":
    main(Path(sys.argv[1]).absolute())
