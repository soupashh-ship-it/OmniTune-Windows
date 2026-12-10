using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace OmniTune.Setup;

public sealed class SetupArgs
{
    public bool Silent { get; set; }
    public string Dir { get; set; } = "";
    public bool Desktop { get; set; }
    public bool NoStartMenu { get; set; }
    public bool Autostart { get; set; }
    public bool Launch { get; set; }
    public bool Uninstall { get; set; }
    public bool RemoveData { get; set; }
    public bool Help { get; set; }
    public string Lang { get; set; } = "";
    public string ScreenshotDir { get; set; } = "";

    public static bool TryParse(string[] rawArgs, out SetupArgs result, out string error)
    {
        result = new SetupArgs();
        error = "";

        for (int i = 0; i < rawArgs.Length; i++)
        {
            var arg = rawArgs[i];
            if (string.IsNullOrWhiteSpace(arg)) continue;

            if (arg.StartsWith("/D=", StringComparison.OrdinalIgnoreCase) ||
                arg.StartsWith("-D=", StringComparison.OrdinalIgnoreCase))
            {
                var val = string.Join(" ", rawArgs[i..])[3..].Trim().Trim('"');
                if (string.IsNullOrWhiteSpace(val)) { error = "/D="; return false; }
                result.Dir = val;
                break;
            }

            if (arg.StartsWith("/LANG=", StringComparison.OrdinalIgnoreCase) ||
                arg.StartsWith("--LANG=", StringComparison.OrdinalIgnoreCase))
            {
                result.Lang = arg[(arg.IndexOf('=') + 1)..].Trim().Trim('"');
                continue;
            }

            if (arg.Equals("--screenshot", StringComparison.OrdinalIgnoreCase))
            {
                if (i + 1 >= rawArgs.Length || string.IsNullOrWhiteSpace(rawArgs[i + 1]))
                {
                    error = "--screenshot";
                    return false;
                }
                result.ScreenshotDir = rawArgs[++i];
                continue;
            }

            if (arg[0] is not ('/' or '-')) { error = arg; return false; }
            var key = arg.TrimStart('/', '-').ToUpperInvariant();
            switch (key)
            {
                case "S":
                case "SILENT":
                case "QUIET":
                    result.Silent = true;
                    break;
                case "DESKTOP":
                    result.Desktop = true;
                    break;
                case "NOSTARTMENU":
                    result.NoStartMenu = true;
                    break;
                case "AUTOSTART":
                    result.Autostart = true;
                    break;
                case "LAUNCH":
                    result.Launch = true;
                    break;
                case "UNINSTALL":
                    result.Uninstall = true;
                    break;
                case "REMOVEDATA":
                    result.RemoveData = true;
                    break;
                case "?":
                case "H":
                case "HELP":
                    result.Help = true;
                    break;
                default:
                    error = arg;
                    return false;
            }
        }

        if (result.RemoveData && !result.Uninstall) { error = "/REMOVEDATA requires /UNINSTALL"; return false; }
        if (result.Uninstall && !string.IsNullOrEmpty(result.Dir)) { error = "/D= cannot be combined with /UNINSTALL"; return false; }
        return true;
    }
}
