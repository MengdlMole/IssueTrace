#include "local_materials.hpp"
#include "html_report.hpp"
#include "local_queries.hpp"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <stdexcept>

namespace {

QString text(const std::string& value) { return QString::fromStdString(value); }

void writeJson(FILE* output, const QJsonObject& object) {
    const auto json = QJsonDocument(object).toJson(QJsonDocument::Compact);
    std::fwrite(json.constData(), 1, static_cast<std::size_t>(json.size()), output);
    std::fputc('\n', output);
}

using local_queries::issueFields;

QString readStdin() {
    QFile input;
    constexpr qint64 limit = 1024 * 1024;
    if (!input.open(stdin, QIODevice::ReadOnly)) {
        throw std::runtime_error("Unable to open standard input");
    }
    const auto bytes = input.read(limit + 1);
    if (input.error() != QFileDevice::NoError || bytes.size() > limit) {
        throw std::runtime_error("Unable to read standard input, or input exceeds 1 MiB");
    }
    return QString::fromUtf8(bytes);
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("issuetrace-cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral(ISSUETRACE_APP_VERSION));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("IssueTrace local workspace tools"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("scope"), QStringLiteral("local"));
    parser.addPositionalArgument(QStringLiteral("command"),
        QStringLiteral("init, create, list, show, record, import, import-relay, prepare-return, archive, export, export-table, export-html, report, serve"));
    const QCommandLineOption workspace(QStringLiteral("workspace"),
        QStringLiteral("Explicit local workspace path"), QStringLiteral("directory"));
    const QCommandLineOption title(QStringLiteral("title"), QStringLiteral("Event title"),
        QStringLiteral("text"));
    const QCommandLineOption issue(QStringLiteral("event"), QStringLiteral("Event ID"), QStringLiteral("id"));
    const QCommandLineOption type(QStringLiteral("type"), QStringLiteral("note, progress, or conclusion"),
        QStringLiteral("type"), QStringLiteral("note"));
    const QCommandLineOption body(QStringLiteral("text"), QStringLiteral("Record text"),
        QStringLiteral("text"));
    const QCommandLineOption standardInput(QStringLiteral("stdin"), QStringLiteral("Read record text from stdin"));
    const QCommandLineOption file(QStringLiteral("file"), QStringLiteral("Local attachment, repeatable"),
        QStringLiteral("path"));
    const QCommandLineOption output(QStringLiteral("output"), QStringLiteral("Archive destination or .xlsx / .html output path"),
        QStringLiteral("path"));
    const QCommandLineOption entry(QStringLiteral("entry"), QStringLiteral("Archive this timeline record, repeatable"),
        QStringLiteral("id"));
    const QCommandLineOption overviewOnly(QStringLiteral("overview-only"),
        QStringLiteral("Archive event overview without timeline records"));
    const QCommandLineOption content(QStringLiteral("include-content"), QStringLiteral("Include bodies in show or latest progress and conclusion in export-html"));
    const QCommandLineOption json(QStringLiteral("json"), QStringLiteral("Emit JSON (default)"));
    const QCommandLineOption group("group", "Group path", "group");
    const QCommandLineOption tag("tag", "Tag (repeatable for creation)", "tag");
    const QCommandLineOption query("query", "Search by title", "text");
    const QCommandLineOption owner("owner", "Set or filter by handler", "text");
    const QCommandLineOption eventVersion("event-version", "Affected version for event creation", "text");
    const QCommandLineOption service("service", "Service for event creation", "text");
    const QCommandLineOption ticket("ticket", "Tracking ticket for event creation", "text");
    const QCommandLineOption priority("priority", "Creation priority: low, normal, high, urgent", "level");
    const QCommandLineOption status("status", "Filter by status", "status");
    const QCommandLineOption reporter("reporter", "Reporter for event creation", "name");
    const QCommandLineOption dateField("date-field", "created, updated or completed", "field", "created");
    const QCommandLineOption from("from", "Inclusive UTC date or Unix seconds", "time");
    const QCommandLineOption until("until", "Exclusive UTC date or Unix seconds", "time");
    const QCommandLineOption by("by", "group, tag, status, day or month", "dimension", "group");
    const QCommandLineOption port("port", "Loopback Desk API port", "port", "8410");
    const QCommandLineOption allowCreate("allow-create", "Enable event creation through the Desk API");
    const QCommandLineOption allowRecord("allow-record", "Enable timeline append through the Desk API");
    const QCommandLineOption minutes("minutes", "Replace current stage total minutes", "minutes");
    const QCommandLineOption attachment("attachment", "Selected Desk attachment ID, repeatable", "id");
    parser.addOptions({minutes, attachment, workspace, title, issue, type, body, standardInput, file, output,
                       entry, overviewOnly, content, json, group, tag, query, owner, status,
                       reporter, eventVersion, service, ticket, priority,
                       dateField, from, until, by, port, allowCreate, allowRecord});
    parser.process(application);
    try {
        const auto args = parser.positionalArguments();
        if (args.size() != 2 || args[0] != QStringLiteral("local")) {
            throw std::invalid_argument("Expected local <command>. See --help");
        }
        const auto command = args[1];
        if (command != "create" && (parser.isSet(eventVersion) || parser.isSet(service) ||
                                   parser.isSet(ticket) || parser.isSet(priority)))
            throw std::invalid_argument("--event-version, --service, --ticket and --priority require local create");
        const auto directory = parser.value(workspace);
        if (directory.trimmed().isEmpty()) throw std::invalid_argument("--workspace is required");
        if (command != QStringLiteral("init") &&
            !QFileInfo(QFileInfo(directory).absoluteFilePath() + QStringLiteral("/issuetrace.db")).isFile()) {
            throw std::runtime_error("Workspace does not exist. Use local init to create it");
        }
        const auto typeName = parser.value(type);
        const auto issueId = parser.value(issue);
        const auto require = [&](const QCommandLineOption& option) {
            if (parser.value(option).trimmed().isEmpty()) {
                throw std::invalid_argument(
                    (QStringLiteral("--") + option.names().front() + QStringLiteral(" is required")).toStdString());
            }
        };
        const QStringList commands{QStringLiteral("init"), QStringLiteral("create"),
            QStringLiteral("list"), QStringLiteral("show"), QStringLiteral("record"),
            QStringLiteral("import"), QStringLiteral("import-relay"), QStringLiteral("prepare-return"), QStringLiteral("archive"), QStringLiteral("export"),
            QStringLiteral("export-table"), QStringLiteral("export-html"), QStringLiteral("report"), QStringLiteral("serve")};
        if (!commands.contains(command)) throw std::invalid_argument("Unknown local command. See --help");
        issuetrace::IssueStore store(local_materials::nativePath(QFileInfo(directory).absoluteFilePath()));
        local_queries::Parameters filters;
        for (const auto& [key, option] : {
            std::pair{"group", &group}, std::pair{"tag", &tag}, std::pair{"q", &query}, std::pair{"owner", &owner},
            std::pair{"status", &status}, std::pair{"dateField", &dateField}, std::pair{"from", &from},
            std::pair{"until", &until}, std::pair{"by", &by}}) filters.insert(key, parser.value(*option));
        QJsonObject result{{QStringLiteral("ok"), true}};
        if (command == QStringLiteral("init")) {
            result.insert(QStringLiteral("workspace"), QFileInfo(directory).absoluteFilePath());
        } else if (command == QStringLiteral("create")) {
            require(title);
            if (parser.isSet(standardInput) && parser.isSet(body))
                throw std::invalid_argument("Choose either --text or --stdin");
            result = local_queries::create(store, {{"title", parser.value(title)}, {"reporter", parser.value(reporter)},
                {"owner", parser.value(owner)}, {"version", parser.value(eventVersion)},
                {"service", parser.value(service)}, {"ticket", parser.value(ticket)}, {"priority", parser.value(priority)},
                {"description", parser.isSet(standardInput) ? readStdin() : parser.value(body)},
                {"group", parser.value(group)}, {"tags", QJsonArray::fromStringList(parser.values(tag))}});
        } else if (command == QStringLiteral("list")) {
            QJsonArray events;
            const auto asOf = QDateTime::currentMSecsSinceEpoch();
            for (const auto& event : local_queries::select(store, filters)) events.append(issueFields(event, asOf));
            result.insert(QStringLiteral("events"), events);
        } else if (command == "export-html") {
            require(output);
            const auto events = local_queries::select(store, filters);
            const auto path = QFileInfo(parser.value(output)).absoluteFilePath();
            html_report::write(store, events, path, parser.isSet(content));
            result.insert("path", path);
            result.insert("total", static_cast<qint64>(events.size()));
        } else if (command == "report" || command == "export-table" || command == "export") {
            const auto events = local_queries::select(store, filters);
            if (command == "report") result = local_queries::report(events, filters);
            if (command == "export") {
                require(output);
                result = local_queries::archiveBatch(store, events, parser.value(output), parser.isSet(overviewOnly));
            } else if (command == "export-table" || parser.isSet(output)) {
                require(output);
                const auto path = QFileInfo(parser.value(output)).absoluteFilePath();
                local_queries::writeTable(events, command == "report" ? result : QJsonObject{}, path);
                result.insert("path", path);
                result.insert("total", static_cast<qint64>(events.size()));
            }
        } else if (command == "serve") {
            bool ok = false;
            const auto portNumber = parser.value(port).toInt(&ok);
            if (!ok || portNumber < 1 || portNumber > 65535) throw std::invalid_argument("Invalid port");
            return local_queries::serve(store, portNumber, parser.isSet(allowCreate), parser.isSet(allowRecord));
        } else if (command == "prepare-return") {
            require(issue);
            require(output);
            if (parser.isSet(standardInput) == parser.isSet(body) || parser.isSet(file))
                throw std::invalid_argument("Choose --text or --stdin and use --attachment for files");
            local_materials::prepareReturn(store, issueId, parser.value(output),
                parser.isSet(standardInput) ? readStdin() : parser.value(body),
                parser.value(minutes), parser.values(attachment));
            result.insert("path", parser.value(output));
        } else if (command == "import-relay") {
            if (parser.values(file).size() != 1 || parser.isSet(issue))
                throw std::invalid_argument("Use import-relay --file <Relay.zip> without --event");
            const auto imported = local_materials::importRelayArchive(store, parser.value(file));
            result.insert("eventId", text(imported.issueId));
            result.insert("revision", static_cast<qint64>(imported.revision));
            result.insert("created", imported.created);
            result.insert("appended", imported.appended);
        } else if (command == QStringLiteral("show")) {
            require(issue);
            result = local_queries::detail(store, issueId, parser.isSet(content));
            if (result.isEmpty()) throw std::runtime_error("Event not found");
        } else if (command == QStringLiteral("archive")) {
            require(issue);
            require(output);
            if (parser.isSet(overviewOnly) && parser.isSet(entry)) {
                throw std::invalid_argument("Choose either --overview-only or --entry");
            }
            std::optional<QStringList> selected;
            if (parser.isSet(overviewOnly) || parser.isSet(entry)) selected = parser.values(entry);
            result.insert(QStringLiteral("path"), local_materials::archiveIssue(
                store, issueId, parser.value(output), selected));
        } else {
            require(issue);
            if (parser.isSet(standardInput) && parser.isSet(body)) {
                throw std::invalid_argument("Choose either --text or --stdin");
            }
            if (command == QStringLiteral("import") && !parser.isSet(file)) {
                throw std::invalid_argument("import requires at least one --file");
            }
            if (command == QStringLiteral("record") && parser.isSet(file)) {
                throw std::invalid_argument("Use local import to attach files");
            }
            const auto record = local_materials::importRecord(store, issueId, typeName,
                parser.isSet(standardInput) ? readStdin() : parser.value(body), parser.values(file));
            result.insert(QStringLiteral("eventId"), issueId);
            result.insert(QStringLiteral("entryId"), text(record.id));
        }
        writeJson(stdout, result);
        return 0;
    } catch (const std::exception& error) {
        writeJson(stderr, {{QStringLiteral("ok"), false},
            {QStringLiteral("error"), QString::fromUtf8(error.what())}});
        return 1;
    }
}
