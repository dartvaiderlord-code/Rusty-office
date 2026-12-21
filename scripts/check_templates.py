"""Check template and macro classes without re-saving the packages in a second editor."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

binary = Path(sys.argv[1]).absolute()
poi = Path(sys.argv[2]).absolute()


def verify_conversion(operation, source, copy):
    before = source.read_bytes()
    subprocess.run([binary, operation, source, copy], check=True)
    assert source.read_bytes() == before
    obj = json.loads(subprocess.check_output([binary, 'info', copy]))['result']
    assert '.' + obj['format'] == copy.suffix
    with ZipFile(source) as a, ZipFile(copy) as b:
        assert b.testzip() is None
        assert set(a.namelist()) == set(b.namelist())
        assert a.read('[Content_Types].xml') != b.read('[Content_Types].xml')
        for part in a.namelist():
            if part != '[Content_Types].xml':
                assert a.read(part) == b.read(part), part
        if source.stem == 'SimpleMacro':
            assert any(n.lower().endswith('/vbaproject.bin') for n in a.namelist())
    saved = copy.read_bytes()
    refusal = subprocess.run([binary, operation, source, copy], capture_output=True)
    assert refusal.returncode != 0 and copy.read_bytes() == saved


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for n, (filename, ext) in enumerate([
        ('ChronologicalResume.dotx', '.docx'), ('test.dotx', '.docx'), ('test.xltx', '.xlsx'),
        ('SimpleMacro.docm', '.dotm'), ('SimpleMacro.xlsm', '.xltm'),
        ('SimpleStrict.xlsx', '.xltx'), ('WithChart.xlsx', '.xltx')
    ]):
        source = poi / filename
        converted = root / (str(n) + ext)
        copy = root / (str(n) + source.suffix)
        operations = ['from-template', 'make-template']
        if source.suffix not in ('.xltx', '.dotx'):
            operations.reverse()
        verify_conversion(operations[0], source, converted)
        verify_conversion(operations[1], converted, copy)
        print(filename, 'via', ext, 'round trip OK')
