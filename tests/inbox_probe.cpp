#include "relay_inbox.hpp"
#include "local_materials.hpp"

#include <QCoreApplication>
#include <QTimer>
#include <QFile>
#include <iostream>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc < 3 || argc > 5) return 1;
    const auto args = app.arguments();
    issuetrace::IssueStore store(local_materials::nativePath(args[2]));
    RelayInbox inbox;
    QObject::connect(&inbox, &RelayInbox::failed, &app, [&](const QString& error) {
        if (argc == 4 && args[3] == "expired" && !inbox.sessionLabel().isEmpty()) return app.exit(13);
        std::cerr << error.toStdString() << std::endl;
        app.exit(2);
    });
    bool selected = false;
    QObject::connect(&inbox, &RelayInbox::taken, &inbox, &RelayInbox::download);
    QObject::connect(&inbox, &RelayInbox::page, &app,
        [&](const QString&, const QString&, const QVariantList& rows, bool more) {
            if (argc == 4 && args[3] == "other-team") return inbox.history(12, QString(32, 'b'));
            if (argc == 4 && args[3].startsWith("history")) return inbox.history(12, QString(32, 'a'));
            if (argc == 4 && args[3] == "disconnect") {
                inbox.endOperation();
                return app.exit(inbox.sessionLabel().isEmpty() ? 0 : 14);
            }
            if (argc == 4 && !selected) {
                selected = true;
                return inbox.selectView(args[3]);
            }
            if (more) return inbox.list(true);
            if (rows.isEmpty()) return app.exit(3);
            const auto row = rows.front().toMap();
            if (selected) return inbox.take(row["id"].toLongLong(), row["revision"].toLongLong(), 120);
            inbox.download(row["id"].toLongLong(), row["revision"].toLongLong());
        });
    QObject::connect(&inbox, &RelayInbox::downloaded, &app,
        [&](const QByteArray& bytes, const QString& instance, const QString& actor, qint64 id, qint64 revision) {
            try {
                const issuetrace::RelayLink link{instance.toStdString(), id, revision};
                const auto result = local_materials::importRelayBytes(store, bytes, &link, actor);
                const auto local = store.localRelayIssue(link.instanceId, id);
                if (!local || local->deleted || local->issueId != result.issueId || local->revision != revision) return app.exit(4);
                std::cout << result.issueId << std::endl;
                app.quit();
            } catch (const std::exception& error) {
                std::cerr << error.what() << std::endl;
                app.exit(5);
            }
        });
    QObject::connect(&inbox, &RelayInbox::historyReady, &app, [&](const QVariantMap& event) {
        const bool allowed = args[3] != "history-other";
        if (event["history"].toList().size() != 1 || event["canDownload"].toBool() != allowed)
            return app.exit(9);
        if (args[3] == "history-final")
            return inbox.download(event["id"].toLongLong(), event["revision"].toLongLong());
        app.quit();
    });
    QObject::connect(&inbox, &RelayInbox::returnPreview, &app, [&](const QVariantMap& info) {
        if (info["actor"] != "alice" || info["progress"].toString().isEmpty()) return app.exit(7);
        if (args[4] == "preview") {
            inbox.logout();
            return app.exit(inbox.sessionLabel().isEmpty() ? 0 : 12);
        }
        if (args[4] == "propose") {
            if (info["members"].toList().isEmpty()) return app.exit(9);
            inbox.confirmReturn("bob", 45);
        } else inbox.confirmReturn();
    });
    QObject::connect(&inbox, &RelayInbox::submitted, &app, [&](qint64 id, qint64 revision) {
        inbox.download(id, revision);
    });
    QObject::connect(&inbox, &RelayInbox::authenticated, &app, [&] {
        if (inbox.sessionLabel().isEmpty()) return app.exit(10);
        if (argc <= 4) return inbox.selectView("mine");
        inbox.endOperation();
        if (inbox.sessionLabel().isEmpty()) return app.exit(11);
        QFile file(args[3]);
        if (!file.open(QIODevice::ReadOnly)) return app.exit(8);
        const auto operation = args[4] == "propose" || args[4] == "complete" ? args[4] : QString("progress");
        inbox.previewReturn(file.readAll(), operation);
    });
    QTimer::singleShot(0, &app, [&] {
        inbox.login(args[1], "alice" + QString(40, 'x'), true, argc > 4);
    });
    QTimer::singleShot(10000, &app, [&] { app.exit(6); });
    return app.exec();
}
