#include "local_materials.hpp"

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

QJsonObject issueFields(const issuetrace::StoredIssue& issue) {
    return {{QStringLiteral("id"), text(issue.id)},
            {QStringLiteral("title"), text(issue.title)},
            {QStringLiteral("status"), text(issue.status)},
            {QStringLiteral("updatedAtMs"), static_cast<qint64>(issue.updatedAt)}};
}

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
        QStringLiteral("init, create, list, show, record, import, archive"));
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
    const QCommandLineOption output(QStringLiteral("output"), QStringLiteral("Existing archive destination"),
        QStringLiteral("directory"));
    const QCommandLineOption entry(QStringLiteral("entry"), QStringLiteral("Archive this timeline record, repeatable"),
        QStringLiteral("id"));
    const QCommandLineOption overviewOnly(QStringLiteral("overview-only"),
        QStringLiteral("Archive event overview without timeline records"));
    const QCommandLineOption content(QStringLiteral("include-content"), QStringLiteral("Include event and record bodies in show"));
    const QCommandLineOption json(QStringLiteral("json"), QStringLiteral("Emit JSON (default)"));
    parser.addOptions({workspace, title, issue, type, body, standardInput, file, output,
                       entry, overviewOnly, content, json});
    parser.process(application);
    try {
        const auto args = parser.positionalArguments();
        if (args.size() != 2 || args[0] != QStringLiteral("local")) {
            throw std::invalid_argument("Expected local <command>. See --help");
        }
        const auto command = args[1];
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
            QStringLiteral("import"), QStringLiteral("archive")};
        if (!commands.contains(command)) throw std::invalid_argument("Unknown local command. See --help");
        issuetrace::IssueStore store(local_materials::nativePath(QFileInfo(directory).absoluteFilePath()));
        QJsonObject result{{QStringLiteral("ok"), true}};
        if (command == QStringLiteral("init")) {
            result.insert(QStringLiteral("workspace"), QFileInfo(directory).absoluteFilePath());
        } else if (command == QStringLiteral("create")) {
            require(title);
            result.insert(QStringLiteral("event"), issueFields(store.createIssue(
                parser.value(title).trimmed().toStdString())));
        } else if (command == QStringLiteral("list")) {
            QJsonArray events;
            for (const auto& event : store.listIssues()) events.append(issueFields(event));
            result.insert(QStringLiteral("events"), events);
        } else if (command == QStringLiteral("show")) {
            require(issue);
            const auto event = store.findIssue(issueId.toStdString());
            if (!event) throw std::runtime_error("Event not found");
            auto fields = issueFields(*event);
            if (parser.isSet(content)) {
                fields.insert(QStringLiteral("description"), text(event->originalProblem));
                fields.insert(QStringLiteral("conclusion"), text(event->conclusion));
            }
            result.insert(QStringLiteral("event"), fields);
            QJsonArray records;
            for (const auto& record : store.listTimelineEntries(event->id)) {
                QJsonObject data{{QStringLiteral("id"), text(record.id)},
                                 {QStringLiteral("type"), text(record.type)},
                                 {QStringLiteral("occurredAtMs"), static_cast<qint64>(record.occurredAt)}};
                if (parser.isSet(content)) data.insert(QStringLiteral("content"), text(record.contentMarkdown));
                QJsonArray attachments;
                for (const auto& item : store.listAttachments(record.id)) {
                    attachments.append(QJsonObject{{QStringLiteral("id"), text(item.id)},
                        {QStringLiteral("name"), text(item.originalName)},
                        {QStringLiteral("bytes"), static_cast<qint64>(item.byteSize)}});
                }
                data.insert(QStringLiteral("attachments"), attachments);
                records.append(data);
            }
            result.insert(QStringLiteral("records"), records);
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
