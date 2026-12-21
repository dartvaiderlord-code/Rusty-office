using DocumentFormat.OpenXml;
using DocumentFormat.OpenXml.Packaging;
using DocumentFormat.OpenXml.Validation;

// Validate the original packages read-only. Re-saving with an independent
// editor first would obscure errors in the bytes produced by Rusty Office.
if (args.Length == 0)
{
    Console.Error.WriteLine("Expected one or more DOCX or XLSX paths.");
    return 2;
}

static OpenXmlPackage Open(string path) => Path.GetExtension(path).ToLowerInvariant() switch
{
    ".docx" or ".dotx" or ".dotm" or ".docm" => WordprocessingDocument.Open(path, false),
    ".xlsx" or ".xltx" or ".xltm" or ".xlsm" => SpreadsheetDocument.Open(path, false),
    _ => throw new ArgumentException("Expected a DOCX or XLSX file.")
};

// Compare multiplicities per part, type and diagnostic, ignoring XPath
// indices that can legitimately change when a paragraph has been added.
static Dictionary<string, int> Scan(string path)
{
    using var package = Open(path);
    var scanner = new OpenXmlValidator(FileFormatVersions.Microsoft365) { MaxNumberOfErrors = 10000 };
    var issues = scanner.Validate(package).ToList();
    if (issues.Count >= scanner.MaxNumberOfErrors)
        throw new InvalidDataException("Too many schema diagnostics in " + path);
    return issues.GroupBy(e => $"{e.ErrorType} {e.Id} {e.Part?.Uri} {e.Description}")
                 .ToDictionary(g => g.Key, g => g.Count());
}

if (args is ["--compare", var originals, var outputs])
{
    int checkedFiles = 0, clean = 0, regressions = 0, extraFiles = 0;
    foreach (var path in Directory.GetFiles(outputs).OrderBy(f => f))
    {
        var name = Path.GetFileName(path);
        var extra = name.StartsWith("added-", StringComparison.Ordinal);
        var before = Scan(Path.Combine(originals, extra ? name[6..] : name));
        var after = Scan(path);
        if (extra) extraFiles++;
        else checkedFiles++;
        if (!extra && after.Count == 0) clean++;
        var added = after.Where(p => p.Value > before.GetValueOrDefault(p.Key)).ToList();
        if (added.Count > 0) regressions++;
        Console.WriteLine($"{name} issues {before.Values.Sum()} -> {after.Values.Sum()}");
        foreach (var pair in added.Take(4))
            Console.Error.WriteLine($"INCREASE {name} {pair.Value}x {pair.Key}");
    }
    Console.WriteLine($"Compared {checkedFiles}, entirely clean {clean}, extra Strict edits {extraFiles}, regressions {regressions}");
    return checkedFiles == 41 && extraFiles == 3 && regressions == 0 ? 0 : 1;
}

var validator = new OpenXmlValidator(FileFormatVersions.Microsoft365);
var failed = 0;
foreach (var path in args)
{
    var name = Path.GetFileName(path);
    try
    {
        using var package = Open(path);
        var errors = 0;
        foreach (var error in validator.Validate(package))
        {
            errors++;
            var part = error.Part?.Uri.ToString() ?? "(package)";
            var location = error.Path?.XPath ?? "/";
            Console.Error.WriteLine($"{name} [{error.ErrorType} {error.Id}] {part} {location}");
            Console.Error.WriteLine($"  {error.Description}");
        }
        Console.WriteLine($"{name} — {errors} Open XML validation errors");
        if (errors != 0)
            failed++;
    }
    catch (Exception ex)
    {
        Console.Error.WriteLine($"{name} — {ex.GetType().Name}: {ex.Message}");
        failed++;
    }
}

Console.WriteLine($"Microsoft 365 schema check passed for {args.Length - failed} of {args.Length} packages.");
return failed == 0 ? 0 : 1;
