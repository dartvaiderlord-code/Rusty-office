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

var validator = new OpenXmlValidator(FileFormatVersions.Microsoft365);
var failed = 0;
foreach (var path in args)
{
    var name = Path.GetFileName(path);
    try
    {
        using OpenXmlPackage package = Path.GetExtension(path).ToLowerInvariant() switch
        {
            ".docx" => WordprocessingDocument.Open(path, false),
            ".xlsx" => SpreadsheetDocument.Open(path, false),
            _ => throw new ArgumentException("Expected a DOCX or XLSX file.")
        };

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
