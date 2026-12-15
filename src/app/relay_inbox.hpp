#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QVariantList>
#include <QSet>
#include <functional>

// Short-lived Relay session. No shared browser cookies or persisted credentials.
class RelayInbox final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString sessionLabel READ sessionLabel NOTIFY sessionChanged)
public:
    Q_INVOKABLE bool supportsIncoming() const { return views_.contains("incoming"); }
    QString sessionLabel() const;
    Q_INVOKABLE void login(const QString& address, const QString& key, bool allowHttp, bool keep);
    Q_INVOKABLE void logout();
    Q_INVOKABLE void endOperation();
    Q_INVOKABLE void previewReturn(const QByteArray& payload, const QString& operation);
    Q_INVOKABLE void confirmReturn(const QString& recipient = {}, int offerMinutes = 0);
    Q_INVOKABLE void list(bool more);
    Q_INVOKABLE void selectView(const QString& view);
    Q_INVOKABLE void take(qint64 id, qint64 revision, int checkpointMinutes);
    Q_INVOKABLE void history(qint64 id, const QString& expectedInstance = {});
    Q_INVOKABLE void download(qint64 id, qint64 revision);
signals:
    void sessionChanged();
    void authenticated();
    void returnPreview(const QVariantMap& summary);
    void submitted(qint64 id, qint64 revision);
    void historyReady(const QVariantMap& event);
    void taken(qint64 id, qint64 revision);
    void expired();
    void failed(const QString& message);
    void page(const QString& instance, const QString& actor, const QVariantList& events, bool more);
    void downloaded(const QByteArray& data, const QString& instance, const QString& actor,
                    qint64 id, qint64 revision);
private:
    void clearOperation();
    bool keep_{};
    QJsonObject returnCapabilities_;
    void request(QUrl url, qint64 limit, std::function<void(QByteArray)> done, QByteArray body = {},
                 bool action = false, QByteArray receiptKey = {});
    QByteArray pending_;
    QString operation_;
    QStringList recipients_;
    qint64 pendingId_{}, pendingRevision_{};
    QNetworkAccessManager network_;
    QNetworkReply* active_{};
    QUrl base_;
    QByteArray token_;
    QString instance_, actor_, cursor_, view_;
    QSet<QString> seenCursors_;
    QStringList views_;
    bool automation_{};
};
