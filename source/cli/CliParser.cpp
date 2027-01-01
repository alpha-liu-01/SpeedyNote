#include "CliParser.h"
#include "CliHandler.h"
#include "CliSignal.h"

#include <QCoreApplication>
#include <QTextStream>
#include <cstring>

/**
 * @file CliParser.cpp
 * @brief Implementation of CLI argument parsing.
 * 
 * @see CliParser.h for API documentation
 */

namespace Cli {

// APP_VERSION is defined by CMake via target_compile_definitions
// from the project(VERSION ...) in CMakeLists.txt

// =============================================================================
// CLI Detection
// =============================================================================

bool isCliMode(int argc, char* argv[])
{
    if (argc < 2) {
        return false;  // No arguments - launch GUI
    }
    
    const char* arg1 = argv[1];
    
    // Check for known commands
    if (std::strcmp(arg1, "export-pdf") == 0 ||
        std::strcmp(arg1, "export-snbx") == 0 ||
        std::strcmp(arg1, "import") == 0 ||
        std::strcmp(arg1, "history") == 0 ||
        std::strcmp(arg1, "text") == 0 ||
        std::strcmp(arg1, "sync") == 0) {
        return true;
    }
    
    // Check for help/version flags at position 1
    // (e.g., "speedynote --help" or "speedynote -v")
    if (std::strcmp(arg1, "--help") == 0 ||
        std::strcmp(arg1, "-h") == 0 ||
        std::strcmp(arg1, "--version") == 0 ||
        std::strcmp(arg1, "-v") == 0) {
        return true;
    }
    
    return false;  // Unknown argument - launch GUI
}

Command parseCommand(int argc, char* argv[])
{
    if (argc < 2) {
        return Command::None;
    }
    
    const char* arg1 = argv[1];
    
    // Check for commands
    if (std::strcmp(arg1, "export-pdf") == 0) {
        return Command::ExportPdf;
    }
    if (std::strcmp(arg1, "export-snbx") == 0) {
        return Command::ExportSnbx;
    }
    if (std::strcmp(arg1, "import") == 0) {
        return Command::Import;
    }
    if (std::strcmp(arg1, "history") == 0) {
        return Command::History;
    }
    if (std::strcmp(arg1, "text") == 0) {
        return Command::Text;
    }
    if (std::strcmp(arg1, "sync") == 0) {
        return Command::Sync;
    }
    
    // Check for global flags
    if (std::strcmp(arg1, "--help") == 0 || std::strcmp(arg1, "-h") == 0) {
        return Command::Help;
    }
    if (std::strcmp(arg1, "--version") == 0 || std::strcmp(arg1, "-v") == 0) {
        return Command::Version;
    }
    
    return Command::None;
}

QString commandName(Command cmd)
{
    switch (cmd) {
        case Command::ExportPdf:  return QStringLiteral("export-pdf");
        case Command::ExportSnbx: return QStringLiteral("export-snbx");
        case Command::Import:     return QStringLiteral("import");
        case Command::History:    return QStringLiteral("history");
        case Command::Text:       return QStringLiteral("text");
        case Command::Sync:       return QStringLiteral("sync");
        case Command::Help:       return QStringLiteral("help");
        case Command::Version:    return QStringLiteral("version");
        default:                  return QString();
    }
}

// =============================================================================
// Parser Setup
// =============================================================================

void setupParser(QCommandLineParser& parser, Command cmd)
{
    parser.setApplicationDescription(
        QCoreApplication::translate("CLI", "SpeedyNote - A fast note-taking application"));
    
    // Add standard help option (--help, -h)
    parser.addHelpOption();
    
    // Add version option (--version, -v)
    parser.addVersionOption();
    
    switch (cmd) {
        case Command::ExportPdf:
            parser.addPositionalArgument(
                QStringLiteral("input"),
                QCoreApplication::translate("CLI", "Notebook paths (.snb folders) or directories"),
                QStringLiteral("[input...]"));
            
            parser.addOption(QCommandLineOption(
                {QStringLiteral("o"), QStringLiteral("output")},
                QCoreApplication::translate("CLI", "Output file (single) or directory (batch)"),
                QStringLiteral("path")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("dpi"),
                QCoreApplication::translate("CLI", "Export DPI (default: 150)"),
                QStringLiteral("N"),
                QStringLiteral("150")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("pages"),
                QCoreApplication::translate("CLI", "Page range, e.g., \"1-10,15,20-25\""),
                QStringLiteral("range")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("canvas"),
                QCoreApplication::translate("CLI", "Edgeless canvas: auto, page or sheets (default: auto)"),
                QStringLiteral("layout"),
                QStringLiteral("auto")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("sheet-size"),
                QCoreApplication::translate("CLI", "Edgeless canvas: size of the sheets, A4 to A0 (default: auto)"),
                QStringLiteral("size"),
                QStringLiteral("auto")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("no-metadata"),
                QCoreApplication::translate("CLI", "Don't preserve PDF metadata")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("no-outline"),
                QCoreApplication::translate("CLI", "Don't preserve PDF outline/bookmarks")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("annotations-only"),
                QCoreApplication::translate("CLI", "Export strokes only (blank background)")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("dark-background"),
                QCoreApplication::translate("CLI", "Apply dark mode lightness inversion to PDF backgrounds")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("darken-strokes"),
                QCoreApplication::translate("CLI", "Darken light-coloured strokes for printing")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("skip-image-masking"),
                QCoreApplication::translate("CLI", "Bypass image-region detection and invert entire page")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("overwrite"),
                QCoreApplication::translate("CLI", "Overwrite existing output files")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("recursive"),
                QCoreApplication::translate("CLI", "Search input directories recursively")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("detect-all"),
                QCoreApplication::translate("CLI", "Find bundles without .snb extension")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("fail-fast"),
                QCoreApplication::translate("CLI", "Stop on first error")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("verbose"),
                QCoreApplication::translate("CLI", "Show detailed progress")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("dry-run"),
                QCoreApplication::translate("CLI", "Preview without creating files")));
            break;
            
        case Command::ExportSnbx:
            parser.addPositionalArgument(
                QStringLiteral("input"),
                QCoreApplication::translate("CLI", "Notebook paths (.snb folders) or directories"),
                QStringLiteral("[input...]"));
            
            parser.addOption(QCommandLineOption(
                {QStringLiteral("o"), QStringLiteral("output")},
                QCoreApplication::translate("CLI", "Output file (single) or directory (batch)"),
                QStringLiteral("path")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("no-pdf"),
                QCoreApplication::translate("CLI", "Don't embed source PDF in package")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("overwrite"),
                QCoreApplication::translate("CLI", "Overwrite existing output files")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("recursive"),
                QCoreApplication::translate("CLI", "Search input directories recursively")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("detect-all"),
                QCoreApplication::translate("CLI", "Find bundles without .snb extension")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("fail-fast"),
                QCoreApplication::translate("CLI", "Stop on first error")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("verbose"),
                QCoreApplication::translate("CLI", "Show detailed progress")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("dry-run"),
                QCoreApplication::translate("CLI", "Preview without creating files")));
            break;
            
        case Command::Text:
            parser.addPositionalArgument(
                QStringLiteral("notebook"),
                QCoreApplication::translate("CLI", "The notebook (.snb folder)"),
                QStringLiteral("<notebook>"));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("page"),
                QCoreApplication::translate("CLI", "Only the page with this number"),
                QStringLiteral("number")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("known"),
                QCoreApplication::translate("CLI", "Only what has been read already")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            break;
            
        case Command::History:
            parser.addPositionalArgument(
                QStringLiteral("notebook"),
                QCoreApplication::translate("CLI", "The notebook (.snb folder)"),
                QStringLiteral("<notebook>"));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("page"),
                QCoreApplication::translate("CLI", "Only this page: its number, or its id if it was deleted"),
                QStringLiteral("page")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("restore"),
                QCoreApplication::translate("CLI", "Go back to the version of this time, as in the list"),
                QStringLiteral("time")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            break;
        case Command::Sync:
            parser.addPositionalArgument(
                QStringLiteral("folder"),
                QCoreApplication::translate("CLI", "Folders with notebooks, or single notebooks"),
                QStringLiteral("[folder...]"));

            parser.addOption(QCommandLineOption(
                QStringLiteral("server"),
                QCoreApplication::translate("CLI", "The address of a folder on a WebDAV server"),
                QStringLiteral("url")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("user"),
                QCoreApplication::translate("CLI", "Your name on the server"),
                QStringLiteral("name")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("password-file"),
                QCoreApplication::translate("CLI", "A file with the password, that only you can read"),
                QStringLiteral("file")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("bring-back"),
                QCoreApplication::translate("CLI", "Get back notebooks that were deleted on one side")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("join"),
                QCoreApplication::translate("CLI", "Bring together a notebook that is there more than once")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("add-to-library"),
                QCoreApplication::translate("CLI", "Show notebooks that are new on this device in the launcher")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("allow-http"),
                QCoreApplication::translate("CLI", "Also send the password without encryption")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("dry-run"),
                QCoreApplication::translate("CLI", "Only say what would be done")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("verbose"),
                QCoreApplication::translate("CLI", "Name all notebooks")));

            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            break;
            
        case Command::Import:
            parser.addPositionalArgument(
                QStringLiteral("input"),
                QCoreApplication::translate("CLI", "SNBX package files or directories"),
                QStringLiteral("[input...]"));
            
            parser.addOption(QCommandLineOption(
                {QStringLiteral("d"), QStringLiteral("dest")},
                QCoreApplication::translate("CLI", "Destination directory for notebooks"),
                QStringLiteral("path")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("overwrite"),
                QCoreApplication::translate("CLI", "Overwrite existing notebooks")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("add-to-library"),
                QCoreApplication::translate("CLI", "Add imported notebooks to the launcher timeline")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("recursive"),
                QCoreApplication::translate("CLI", "Search input directories recursively")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("fail-fast"),
                QCoreApplication::translate("CLI", "Stop on first error")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("verbose"),
                QCoreApplication::translate("CLI", "Show detailed progress")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("json"),
                QCoreApplication::translate("CLI", "Output results as JSON")));
            
            parser.addOption(QCommandLineOption(
                QStringLiteral("dry-run"),
                QCoreApplication::translate("CLI", "Preview without creating files")));
            break;
            
        default:
            // No command-specific options for Help/Version/None
            break;
    }
}

// =============================================================================
// Help and Version
// =============================================================================

void showHelp(const QCommandLineParser& parser, Command cmd)
{
    QTextStream out(stdout);
    
    if (cmd == Command::None || cmd == Command::Help) {
        // General help - show available commands
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote [command] [options] [files...]\n"
            "\n"
            "SpeedyNote - A fast note-taking application with PDF annotation support.\n"
            "Includes a powerful CLI for batch operations, scripting, and automation.\n"
            "\n"
            "COMMANDS:\n"
            "  export-pdf      Export notebooks to PDF format\n"
            "  export-snbx     Export notebooks to .snbx packages (portable backup)\n"
            "  import          Import .snbx packages as notebooks\n"
            "  history         List or restore earlier versions of a notebook\n"
            "  text            Print what the handwriting in a notebook says\n"
            "  sync            Merge conflict files, and sync with a WebDAV server\n"
            "  (no command)    Launch GUI application\n"
            "\n"
            "GLOBAL OPTIONS:\n"
            "  -h, --help      Show this help message\n"
            "  -v, --version   Show version information\n"
            "\n"
            "COMMON OPTIONS (work with all commands):\n"
            "  --verbose       Show detailed progress\n"
            "  --json          Output results as JSON (for scripting)\n"
            "  --fail-fast     Stop on first error\n"
            "  --dry-run       Preview without creating files\n"
            "  --recursive     Search directories recursively\n"
            "  --overwrite     Overwrite existing files\n"
            "\n"
            "QUICK START:\n"
            "  # Export all notebooks to PDF\n"
            "  speedynote export-pdf ~/Notes/ -o ~/PDFs/\n"
            "\n"
            "  # Backup notebooks to .snbx packages\n"
            "  speedynote export-snbx ~/Notes/ -o ~/Backup/\n"
            "\n"
            "  # Import .snbx packages\n"
            "  speedynote import ~/Downloads/*.snbx -d ~/Notes/\n"
            "\n"
            "EXIT CODES:\n"
            "  0   All operations succeeded\n"
            "  1   Some files failed or were skipped\n"
            "  2   All files failed\n"
            "  3   Invalid arguments\n"
            "  5   Cancelled (Ctrl+C)\n"
            "\n"
            "Run 'speedynote <command> --help' for command-specific options.\n");
    } else if (cmd == Command::ExportPdf) {
        // PDF export help
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote export-pdf [OPTIONS] [input]... -o <output>\n"
            "\n"
            "Export notebooks to PDF format.\n"
            "\n"
            "ARGUMENTS:\n"
            "  [input]...              Notebook paths (.snb folders) or directories. A notebook in\n"
            "                          the notes folder can be named as it is there: Physics/Optics.\n"
            "                          Without any: all notebooks in the notes folder\n"
            "\n"
            "OUTPUT OPTIONS:\n"
            "  -o, --output <path>     Output file (single) or directory (batch) [required]\n"
            "  --overwrite             Overwrite existing files\n"
            "\n"
            "EXPORT OPTIONS:\n"
            "  --dpi <N>               Export resolution (default: 150)\n"
            "                          Common values: 96 (screen), 150 (draft), 300 (print)\n"
            "  --pages <RANGE>         Page range, e.g., \"1-10,15,20-25\"\n"
            "  --canvas <LAYOUT>       Edgeless canvas: page (one page), sheets (an overview and\n"
            "                          sheets), or auto (sheets if larger than 200 x 200 inches)\n"
            "  --sheet-size <SIZE>     Size of these sheets: A4, A3, A2, A1, A0, or auto\n"
            "  --annotations-only      Export strokes only (blank background, no PDF/grid)\n"
            "  --dark-background      Apply dark mode lightness inversion to PDF backgrounds\n"
            "  --darken-strokes       Darken light-coloured strokes for printing\n"
            "  --skip-image-masking   Bypass image detection, invert entire page\n"
            "  --no-metadata           Don't preserve PDF metadata\n"
            "  --no-outline            Don't preserve PDF bookmarks/outline\n"
            "\n"
            "DISCOVERY OPTIONS:\n"
            "  --recursive             Search directories recursively\n"
            "  --detect-all            Find bundles without .snb extension\n"
            "\n"
            "COMMON OPTIONS:\n"
            "  --verbose               Show detailed progress\n"
            "  --json                  Output results as JSON\n"
            "  --fail-fast             Stop on first error\n"
            "  --dry-run               Preview without creating files\n"
            "  -h, --help              Show this help\n"
            "\n"
            "EXAMPLES:\n"
            "  # Single notebook to PDF\n"
            "  speedynote export-pdf ~/Notes/Lecture.snb -o ~/Desktop/lecture.pdf\n"
            "\n"
            "  # All notebooks at 300 DPI (high quality)\n"
            "  speedynote export-pdf ~/Notes/ -o ~/PDFs/ --dpi 300 --recursive\n"
            "\n"
            "  # Export only annotations (no background)\n"
            "  speedynote export-pdf ~/Notes/*.snb -o ~/PDFs/ --annotations-only\n"
            "\n"
            "  # Preview what would be exported\n"
            "  speedynote export-pdf ~/Notes/ -o ~/PDFs/ --dry-run\n"
            "\n"
            "  # An edgeless canvas on A3 sheets\n"
            "  speedynote export-pdf ~/Notes/Map.snb -o ~/map.pdf --canvas sheets --sheet-size A3\n");
    } else if (cmd == Command::ExportSnbx) {
        // SNBX export help
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote export-snbx [OPTIONS] [input]... -o <output>\n"
            "\n"
            "Export notebooks to .snbx packages (portable backup format).\n"
            "\n"
            "ARGUMENTS:\n"
            "  [input]...              Notebook paths (.snb folders) or directories. A notebook in\n"
            "                          the notes folder can be named as it is there: Physics/Optics.\n"
            "                          Without any: all notebooks in the notes folder\n"
            "\n"
            "OUTPUT OPTIONS:\n"
            "  -o, --output <path>     Output file (single) or directory (batch) [required]\n"
            "  --overwrite             Overwrite existing files\n"
            "\n"
            "EXPORT OPTIONS:\n"
            "  --no-pdf                Don't embed source PDF (smaller package files)\n"
            "\n"
            "DISCOVERY OPTIONS:\n"
            "  --recursive             Search directories recursively\n"
            "  --detect-all            Find bundles without .snb extension\n"
            "\n"
            "COMMON OPTIONS:\n"
            "  --verbose               Show detailed progress\n"
            "  --json                  Output results as JSON\n"
            "  --fail-fast             Stop on first error\n"
            "  --dry-run               Preview without creating files\n"
            "  -h, --help              Show this help\n"
            "\n"
            "EXAMPLES:\n"
            "  # Backup all notebooks with embedded PDFs\n"
            "  speedynote export-snbx ~/Notes/ -o ~/Backup/\n"
            "\n"
            "  # Backup without PDFs (smaller files)\n"
            "  speedynote export-snbx ~/Notes/ -o ~/Backup/ --no-pdf\n"
            "\n"
            "  # Single notebook backup\n"
            "  speedynote export-snbx ~/Notes/Project.snb -o ~/Desktop/project.snbx\n"
            "\n"
            "  # Recursively backup with dry-run preview\n"
            "  speedynote export-snbx ~/Notes/ -o ~/Backup/ --recursive --dry-run\n"
            "\n"
            "NOTE: .snbx packages can be imported on any device with SpeedyNote.\n");
    } else if (cmd == Command::Import) {
        // Import help
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote import [OPTIONS] <input>... [-d <dest>]\n"
            "\n"
            "Import .snbx packages as notebooks.\n"
            "\n"
            "ARGUMENTS:\n"
            "  <input>...              .snbx package files or directories containing them\n"
            "\n"
            "OUTPUT OPTIONS:\n"
            "  -d, --dest <path>       Destination directory (default: the notes folder)\n"
            "  --overwrite             Overwrite existing notebooks\n"
            "\n"
            "LIBRARY OPTIONS:\n"
            "  --add-to-library        Add imported notebooks to the launcher timeline\n"
            "                          (Not needed for what goes into the notes folder)\n"
            "\n"
            "DISCOVERY OPTIONS:\n"
            "  --recursive             Search directories recursively for .snbx files\n"
            "\n"
            "COMMON OPTIONS:\n"
            "  --verbose               Show detailed progress\n"
            "  --json                  Output results as JSON\n"
            "  --fail-fast             Stop on first error\n"
            "  --dry-run               Preview without importing\n"
            "  -h, --help              Show this help\n"
            "\n"
            "EXAMPLES:\n"
            "  # Import packages\n"
            "  speedynote import ~/Downloads/*.snbx\n"
            "\n"
            "  # Import and add to library (shows in launcher)\n"
            "  speedynote import ~/Downloads/*.snbx -d ~/Notes/ --add-to-library\n"
            "\n"
            "  # Import from a backup directory recursively\n"
            "  speedynote import ~/Backup/ -d ~/Notes/ --recursive --add-to-library\n"
            "\n"
            "  # Preview what would be imported\n"
            "  speedynote import ~/Backup/*.snbx -d ~/Notes/ --dry-run\n"
            "\n"
            "NOTE: On Android, imported notebooks are automatically added to the library.\n"
            "      On desktop, use --add-to-library to make them appear in the launcher if they\n"
            "      don't go into the notes folder.\n");
    } else if (cmd == Command::History) {
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote history [OPTIONS] <notebook>\n"
            "\n"
            "List the earlier versions of a notebook that this device has, or go back to one.\n"
            "\n"
            "ARGUMENTS:\n"
            "  <notebook>              The notebook (.snb folder), or its name in the notes folder\n"
            "\n"
            "OPTIONS:\n"
            "  --page <page>           Only this page: its number, or its id if it was deleted\n"
            "  --restore <time>        Go back to the version of this time, as in the list\n"
            "  --json                  Output results as JSON\n"
            "  -h, --help              Show this help\n"
            "\n"
            "EXAMPLES:\n"
            "  # What is there?\n"
            "  speedynote history ~/Notes/Physics.snb\n"
            "\n"
            "  # Page 3 as it was at that time. The rest stays.\n"
            "  speedynote history ~/Notes/Physics.snb --page 3 --restore 2026-12-24T18:30:05\n"
            "\n"
            "NOTE: Close SpeedyNote before you restore something. What the notebook has now\n"
            "      stays in the history.\n");
    } else if (cmd == Command::Text) {
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote text [OPTIONS] <notebook>\n"
            "\n"
            "Print what the handwriting in a notebook says. Pages that haven't been read yet are\n"
            "read for this, which takes a while. The notebook isn't changed.\n"
            "\n"
            "ARGUMENTS:\n"
            "  <notebook>              The notebook (.snb folder), or its name in the notes folder\n"
            "\n"
            "OPTIONS:\n"
            "  --page <number>         Only this page\n"
            "  --known                 Only what has been read already\n"
            "  --json                  Output results as JSON, with the place of each line\n"
            "  -h, --help              Show this help\n"
            "\n"
            "EXAMPLES:\n"
            "  speedynote text Physics > physics.txt\n"
            "  speedynote text ~/Notes/Physics.snb --page 3\n");
    } else if (cmd == Command::Sync) {
        out << QCoreApplication::translate("CLI",
            "Usage: speedynote sync [OPTIONS] [folder...]\n"
            "\n"
            "Bring together notebooks that were changed on several devices.\n"
            "\n"
            "Without a server, this merges the conflict files that Syncthing, Nextcloud, Dropbox,\n"
            "OneDrive and others leave in notebooks, and removes them. With one, it also keeps the\n"
            "folder and a folder on the server the same.\n"
            "\n"
            "ARGUMENTS:\n"
            "  [folder...]             Folders with notebooks, or single notebooks. Without any:\n"
            "                          the notes folder\n"
            "\n"
            "OPTIONS:\n"
            "  --server <url>          A folder on a WebDAV server\n"
            "  --user <name>           Your name on the server\n"
            "  --password-file <file>  A file with the password, that only you can read\n"
            "  --bring-back            Get back notebooks that were deleted on one side\n"
            "  --join                  Bring together a notebook that is there more than once,\n"
            "                          for example because both devices moved it\n"
            "  --add-to-library        Show notebooks that are new on this device in the launcher\n"
            "  --allow-http            Also send the password without encryption\n"
            "  --dry-run               Only say what would be done\n"
            "  --verbose               Name all notebooks, also those without changes\n"
            "  --json                  Output results as JSON\n"
            "  -h, --help              Show this help\n"
            "\n"
            "PASSWORD:\n"
            "  From --password-file, or else from the variable SPEEDYNOTE_SYNC_PASSWORD. Many\n"
            "  servers let you make an app password just for this: use one if you can.\n"
            "\n"
            "EXAMPLES:\n"
            "  # Merge what Syncthing left in the notes folder\n"
            "  speedynote sync\n"
            "\n"
            "  # In another one\n"
            "  speedynote sync ~/Notes\n"
            "\n"
            "  # Sync with a Nextcloud\n"
            "  speedynote sync ~/Notes --server https://cloud.example.org/remote.php/dav/files/ann/Notes/ \\\n"
            "      --user ann --password-file ~/.config/speedynote-password\n"
            "\n"
            "NOTE: A notebook that is open in SpeedyNote is left for the next time. Both versions of\n"
            "      whatever is merged go into the history of the notebook. Notebooks that were deleted\n"
            "      on one side are never deleted on the other.\n");
    } else {
        // Fallback to parser's help text
        out << parser.helpText();
    }
}

void showVersion()
{
    QTextStream out(stdout);
    out << "SpeedyNote " << APP_VERSION << "\n";
}

// =============================================================================
// Main Entry Point
// =============================================================================

int run(QCoreApplication& app, int argc, char* argv[])
{
    Q_UNUSED(app)
    
    // Install signal handlers for graceful Ctrl+C handling
    installSignalHandlers();
    
    // Parse the command
    Command cmd = parseCommand(argc, argv);
    
    // Handle help and version immediately
    if (cmd == Command::Version) {
        showVersion();
        return ExitCode::Success;
    }
    
    if (cmd == Command::Help || cmd == Command::None) {
        QCommandLineParser parser;
        setupParser(parser, Command::None);
        showHelp(parser, cmd);
        return (cmd == Command::Help) ? ExitCode::Success : ExitCode::InvalidArgs;
    }
    
    // Set up parser for the specific command
    QCommandLineParser parser;
    setupParser(parser, cmd);
    
    // Build argument list without the command name
    // (QCommandLineParser doesn't understand subcommands)
    QStringList args = QCoreApplication::arguments();  // argv lacks some letters on Windows
    args.removeAt(1);
    
    // Parse arguments
    if (!parser.parse(args)) {
        QTextStream err(stderr);
        err << QCoreApplication::translate("CLI", "Error: ") 
            << parser.errorText() << "\n\n";
        showHelp(parser, cmd);
        return ExitCode::InvalidArgs;
    }
    
    // Check for help flag on specific command
    if (parser.isSet(QStringLiteral("help"))) {
        showHelp(parser, cmd);
        return ExitCode::Success;
    }
    
    // Check for version flag
    if (parser.isSet(QStringLiteral("version"))) {
        showVersion();
        return ExitCode::Success;
    }
    
    // Dispatch to command handlers
    switch (cmd) {
        case Command::ExportPdf:
            return handleExportPdf(parser);
        case Command::ExportSnbx:
            return handleExportSnbx(parser);
        case Command::Import:
            return handleImport(parser);
        case Command::History:
            return handleHistory(parser);
        case Command::Text:
            return handleText(parser);
        case Command::Sync:
            return handleSync(parser);
        default:
            // Should not reach here - Help/Version/None handled above
            return ExitCode::InvalidArgs;
    }
}

} // namespace Cli
