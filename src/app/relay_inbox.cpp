#include "relay_inbox.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>
#include <memory>
#include <utility>

QString RelayInbox::sessionLabel() const {
    return actor_.isEmpty() ? QString{} : actor_ + " · " + base_.toString();
}

void RelayInbox::clearOperation() {
    if (auto* reply = std::exchange(active_, nullptr)) reply->abort();
    pending_.clear();
    operation_.clear();
    recipients_.clear();
    pendingId_ = pendingRevision_ = 0;
    cursor_.clear();
    seenCursors_.clear();
    view_.clear();
}

void RelayInbox::endOperation() {
    if (keep_ && !actor_.isEmpty()) clearOperation();
    else logout();
}

void RelayInbox::logout() {
    clearOperation();
    network_.clearAccessCache();
    token_.clear();
    instance_.clear();
    actor_.clear();
    views_.clear();
    returnCapabilities_ = {};
    automation_ = keep_ = false;
    base_.clear();
    emit sessionChanged();
}

void RelayInbox::request(QUrl url, qint64 limit, std::function<void(QByteArray)> done, QByteArray body, bool action, QByteArray receiptKey) {
    if (active_ || token_.isEmpty()) return emit failed("连接已关闭或请求仍在进行中");
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setRawHeader("Authorization", "Bearer " + token_);
    const bool posting = !body.isEmpty();
    if (posting && !action && returnCapabilities_["receipts"].toBool())
        receiptKey = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    if (!receiptKey.isEmpty()) request.setRawHeader("Idempotency-Key", receiptKey);
    if (posting) request.setRawHeader("Content-Type", action ? "application/json" : "application/octet-stream");
    auto* reply = active_ = posting ? network_.post(request, body) : network_.get(request);
    reply->setReadBufferSize(256 * 1024);
    QTimer::singleShot(60000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
    auto data = std::make_shared<QByteArray>();
    connect(reply, &QIODevice::readyRead, this, [reply, limit, data] {
        data->append(reply->readAll());
        if (data->size() > limit) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, limit, posting, action, receiptKey, done = std::move(done)]() mutable {
        reply->deleteLater();
        if (active_ != reply) return;
        active_ = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (actor_.isEmpty() && status != 401 &&
            (status != 200 || data->size() > limit || reply->error() != QNetworkReply::NoError)) logout();
        if (status == 401) {
            logout();
            emit expired();
            return emit failed("密钥无效或已失效，请重新连接");
        }
        if (!receiptKey.isEmpty() && (status == 0 || status >= 500 ||
            (status == 200 && (reply->error() != QNetworkReply::NoError || data->size() > limit ||
                               !QJsonDocument::fromJson(*data).isObject())) || (!posting && status != 200))) {
            if (!posting) return emit failed("未能核对回执，请在 Relay 检查处理记录，勿直接重试。");
            auto check = reply->request().url();
            check.setPath(check.path() + "/receipt");
            this->request(check, 65536, std::move(done), {}, false, receiptKey);
            return;
        }
        if (action && status == 409) return emit failed("事件或邀请已变化，未接手。请刷新收件箱。");
        if (action && status == 400) return emit failed("请检查下次更新期限或升级 Relay");
        if (status == 409) return emit failed("版本已变化，未提交。请先更新材料并重新核对进展。");
        if (posting && (status == 400 || status == 413))
            return emit failed("Relay 拒绝回传，请检查成员、内容、期限及材料总量。");
        if (posting && (status == 0 || status >= 500 || (status == 200 && reply->error() != QNetworkReply::NoError)))
            return emit failed("提交结果未知，请先在 Relay 核对处理记录，勿直接重试。");
        if (status == 403 || status == 404) return emit failed("无权访问或事件已变化，请刷新列表");
        if (data->size() > limit) return emit failed("Relay 响应超过大小限制");
        if (status != 200 || reply->error() != QNetworkReply::NoError)
            return emit failed("连接失败，请检查地址、证书或网络。仅支持直连，不跟随重定向。");
        done(std::move(*data));
    });
}

void RelayInbox::login(const QString& address, const QString& key, bool allowHttp, bool keep) {
    logout();
    const QUrl url(address.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        url.hasQuery() || url.hasFragment() || (!url.path().isEmpty() && url.path() != "/") ||
        !(url.scheme() == "https" || (allowHttp && url.scheme() == "http")))
        return emit failed("请使用 HTTPS 根地址，使用 HTTP 需确认明文传输");
    if (!QRegularExpression("^[!-~]{32,256}$").match(key.trimmed()).hasMatch())
        return emit failed("请输入有效的 Relay 成员密钥");
    base_ = url;
    token_ = key.trimmed().toLatin1();
    request(base_.resolved(QUrl("/api/v1/capabilities")), 65536, [this, keep](QByteArray bytes) {
        const auto caps = QJsonDocument::fromJson(bytes).object();
        const auto identity = caps["identity"].toObject();
        instance_ = caps["instanceId"].toString();
        actor_ = identity["id"].toString();
        if (caps["target"] != "relay" || caps["apiVersion"].toInt() != 1 ||
            !QRegularExpression("^[0-9a-f]{32}$").match(instance_).hasMatch() ||
            actor_.isEmpty() || identity["role"] == "super_admin") {
            logout();
            return emit failed("请连接支持材料导入的 Relay，并使用处理人的密钥");
        }
        for (const auto& view : caps["inboxViews"].toArray()) views_.append(view.toString());
        automation_ = identity["automation"].toBool();
        returnCapabilities_ = caps["deskReturn"].toObject();
        keep_ = keep;
        emit sessionChanged();
        emit authenticated();
    });
}

void RelayInbox::selectView(const QString& view) {
    if (active_) return emit failed("请等待当前请求完成");
    view_ = view;
    cursor_.clear();
    list(false);
}

void RelayInbox::list(bool more) {
    if (actor_.isEmpty() || (more && cursor_.isEmpty())) return emit failed("请重新连接");
    if (!more) seenCursors_.clear();
    QUrl url = base_.resolved(QUrl("/api/v1/events"));
    QUrlQuery query;
    if (view_ == "mine") {
        query.addQueryItem("owner", actor_);
        query.addQueryItem("status", "inProgress");
    } else {
        if ((view_ != "available" && view_ != "incoming") || !views_.contains(view_))
            return emit failed("当前 Relay 不支持此收件箱视图，请升级服务");
        if (view_ == "available" && automation_)
            return emit failed("自动化账号不能认领公共事件，请使用本人成员密钥");
        query.addQueryItem("inbox", view_);
    }
    query.addQueryItem("sort", "updated");
    query.addQueryItem("order", "desc");
    if (more) query.addQueryItem("cursor", cursor_);
    url.setQuery(query);
    request(url, 16 * 1024 * 1024, [this](QByteArray bytes) {
        const auto result = QJsonDocument::fromJson(bytes).object();
        if (!result["events"].isArray()) return emit failed("Relay 返回了无效的事件列表");
        QVariantList rows;
        for (const auto& value : result["events"].toArray()) {
            const auto row = value.toObject();
            const auto offer = row["offer"].toObject();
            if ((view_ == "mine" && (row["owner"] != actor_ || row["status"] != "inProgress")) ||
                (view_ == "available" && (row["status"] != "queued" || !offer.isEmpty())) ||
                (view_ == "incoming" && offer["recipient"] != actor_) ||
                row["id"].toInteger() <= 0 || row["revision"].toInteger(-1) < 0)
                return emit failed("处理人或事件数据不匹配，请刷新");
            rows.append(row.toVariantMap());
        }
        const auto next = result["nextCursor"];
        if ((!next.isUndefined() && !next.isNull() && !next.isString()) ||
            (!next.toString().isEmpty() && seenCursors_.contains(next.toString())))
            return emit failed("Relay 分页游标异常，请刷新列表");
        cursor_ = next.toString();
        if (!cursor_.isEmpty()) seenCursors_.insert(cursor_);
        emit page(instance_, actor_, rows, !cursor_.isEmpty());
    });
}

void RelayInbox::take(qint64 id, qint64 revision, int checkpointMinutes) {
    if (actor_.isEmpty() || !views_.contains(view_) || (view_ != "available" && view_ != "incoming") ||
        (view_ == "available" && automation_) || id <= 0 || revision < 0)
        return emit failed("请重新核对收件箱中的事件");
    if (checkpointMinutes < 1 || checkpointMinutes > 43200)
        return emit failed("下次更新期限须在 1 至 43200 分钟之间");
    const QJsonObject command{{"type", view_ == "available" ? "claim" : "accept"},
                              {"instanceId", instance_}, {"revision", revision},
                              {"checkpointMinutes", checkpointMinutes}};
    request(base_.resolved(QUrl(QString("/api/v1/events/%1/actions").arg(id))), 16 * 1024 * 1024,
            [this, id, revision](QByteArray data) {
        const auto event = QJsonDocument::fromJson(data).object();
        const auto updated = event["revision"].toInteger(-1);
        if (event["id"].toInteger() != id || event["owner"] != actor_ ||
            event["status"] != "inProgress" || updated <= revision)
            return emit failed("无法确认接手结果，请刷新“我处理中”核对");
        emit taken(id, updated);
    }, QJsonDocument(command).toJson(QJsonDocument::Compact), true);
}

void RelayInbox::history(qint64 id, const QString& expectedInstance) {
    if (!expectedInstance.isEmpty() && expectedInstance != instance_)
        return emit failed("当前团队与事件来源不一致，请断开后切换团队");
    if (actor_.isEmpty() || id <= 0) return emit failed("请重新连接");
    request(base_.resolved(QUrl(QString("/api/v1/events/%1").arg(id))), 16 * 1024 * 1024,
            [this, id](QByteArray data) {
        const auto event = QJsonDocument::fromJson(data).object();
        if (event["id"].toInteger() != id || !event["history"].isArray() || !event["stages"].isArray())
            return emit failed("团队记录格式不正确，请刷新收件箱");
        const auto stages = event["stages"].toArray();
        const bool current = event["status"] == "inProgress" && event["owner"] == actor_;
        const bool finalOwner = event["status"] == "completed" && !stages.isEmpty() &&
                                stages.last().toObject()["owner"] == actor_;
        auto detail = event.toVariantMap();
        // Only a display hint. Relay still authorizes the material request,
        // and the importer checks the exact instance, revision and handler.
        detail.insert("canDownload", !automation_ && (current || finalOwner));
        emit historyReady(detail);
    });
}

void RelayInbox::download(qint64 id, qint64 revision) {
    if (actor_.isEmpty() || id <= 0) return emit failed("请重新连接");
    request(base_.resolved(QUrl(QString("/api/v1/events/%1/material").arg(id))), 100 * 1024 * 1024,
        [this, id, revision](QByteArray bytes) { emit downloaded(bytes, instance_, actor_, id, revision); });
}

void RelayInbox::previewReturn(const QByteArray& payload, const QString& operation) {
    if (actor_.isEmpty() || active_) return emit failed("请先连接团队并等待请求完成");
    clearOperation();
    if (operation != "progress" &&
        ((operation != "complete" && operation != "propose") ||
         !returnCapabilities_["onlineActionsV2"].toArray().contains(operation)))
        return emit failed("当前服务不支持在线移交或结案，请升级 Relay");
    operation_ = operation;
    if (returnCapabilities_["version"].toInt() != 1)
        return emit failed("此 Relay 未声明在线回传支持，请升级服务或使用离线方式");
    const auto end = payload.indexOf('\n');
    const auto header = QJsonDocument::fromJson(payload.left(end)).object();
    const auto id = header["eventId"].toInteger();
    const auto revision = header["revision"].toInteger(-1);
    if (end < 1 || header["instanceId"] != instance_ || id <= 0 || revision < 0)
        return emit failed("回传目标与本地关联的 Relay 实例不一致");
    request(base_.resolved(QUrl(QString("/api/v1/events/%1").arg(id))), 16 * 1024 * 1024,
            [this, id, revision, header, payload](QByteArray data) {
        const auto event = QJsonDocument::fromJson(data).object();
        const auto stages = event["stages"].toArray();
        if (event["id"].toInteger() != id || event["status"] != "inProgress" ||
            event["owner"] != actor_ || stages.isEmpty() || stages.last().toObject()["owner"] != actor_)
            return emit failed("事件已结束或你不是当前处理人，未提交");
        if (event["revision"].toInteger(-1) != revision)
            return emit failed("团队版本已变化，请核对并更新材料后再回传");
        auto summary = header.toVariantMap();
        summary.insert("title", event["title"].toString());
        summary.insert("actor", actor_);
        summary.insert("server", base_.toString());
        summary.insert("previousMinutes", stages.last().toObject()["effortMinutes"].toInt());
        const auto ready = [this, payload, id, revision](const QVariantMap& preview) {
            pending_ = payload;
            pendingId_ = id;
            pendingRevision_ = revision;
            emit returnPreview(preview);
        };
        if (operation_ != "propose") {
            if (operation_ == "complete" && event["offer"].isObject())
                summary.insert("cancelRecipient", event["offer"].toObject()["recipient"].toString());
            return ready(summary);
        }
        if (event["offer"].isObject())
            return emit failed("已有待接受的移交，请先在 Relay 中处理现有邀请");
        request(base_.resolved(QUrl("/api/v1/context")), 1024 * 1024,
                [this, summary, ready](QByteArray bytes) mutable {
            const auto context = QJsonDocument::fromJson(bytes).object();
            if (context["actor"] != actor_) return emit failed("成员身份已变化，请重新连接");
            QVariantList options;
            for (const auto& item : context["members"].toArray()) {
                const auto member = item.toObject();
                const auto id = member["id"].toString();
                if (id.isEmpty() || id == actor_ || member["role"] == "super_admin" ||
                    (context["automation"].toBool() && member["automation"].toBool())) continue;
                recipients_.append(id);
                options.append(QVariantMap{{"id", id}, {"label", member["label"].toString() + " · " + id}});
            }
            if (options.isEmpty()) return emit failed("没有可移交的成员");
            summary.insert("members", options);
            ready(summary);
        });
    });
}

void RelayInbox::confirmReturn(const QString& recipient, int offerMinutes) {
    if (pending_.isEmpty() || active_) return emit failed("请重新预览后再提交");
    const auto operation = operation_;
    auto body = std::exchange(pending_, QByteArray{});
    if (operation != "progress") {
        const auto end = body.indexOf('\n');
        auto header = QJsonDocument::fromJson(body.left(end)).object();
        header["version"] = 2;
        header["operation"] = operation;
        const auto text = header.take("progress");
        header["text"] = text;
        if (operation == "propose") {
            if (!recipients_.contains(recipient) || offerMinutes < 1 || offerMinutes > 43200)
                return emit failed("请选择接手人并确认移交期限");
            header["recipient"] = recipient;
            header["offerMinutes"] = offerMinutes;
        }
        const auto json = QJsonDocument(header).toJson(QJsonDocument::Compact);
        if (json.size() > 65536) return emit failed("请缩短文字或减少附件");
        body.replace(0, end, json);
    }
    const auto id = pendingId_;
    const auto revision = pendingRevision_;
    request(base_.resolved(QUrl(QString("/api/v1/events/%1/desk-return").arg(id))), 16 * 1024 * 1024,
            [this, id, revision, operation, recipient](QByteArray data) {
        const auto event = QJsonDocument::fromJson(data).object();
        const auto updated = event["revision"].toInteger(-1);
        const auto stages = event["stages"].toArray();
        const bool completed = event["status"] == "completed" &&
            ((!stages.isEmpty() && stages.last().toObject()["owner"] == actor_) ||
             (event["submittedBy"] == actor_ && event["operation"] == "complete"));
        if (event["id"].toInteger() != id || updated <= revision ||
            (returnCapabilities_["receipts"].toBool() &&
             (event["submittedBy"] != actor_ || event["operation"] != operation)) ||
            (operation == "complete" ? !completed : event["owner"] != actor_) ||
            (operation == "propose" && event["offer"].toObject()["recipient"] != recipient))
            return emit failed("回执无法验证，请在 Relay 核对提交结果");
        emit submitted(id, updated);
    }, std::move(body));
}
