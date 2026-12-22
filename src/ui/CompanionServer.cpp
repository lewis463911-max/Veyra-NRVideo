#include "veyra/ui/CompanionServer.h"
#include "CompanionQr.h"
#include "veyra/Log.h"
#include "veyra/ui/CompanionModel.h"

#include <QBuffer>
#include <QFile>
#include <QHostAddress>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTcpSocket>
#include <QUdpSocket>
#include <algorithm>
#include <format>
#include <memory>
#include <utility>

namespace veyra::ui {
namespace {
constexpr quint16 kPort = 18780;
constexpr qsizetype kMaxHead = 8192, kMaxBody = 4096;
constexpr int kMaxConnections = 24;

QString randomKey() {
    // No look-alikes: the address may be typed by hand.
    static constexpr char letters[] = "abcdefghjkmnpqrstuvwxyz23456789";
    QString key;
    for (int i = 0; i < 10; ++i) key += QLatin1Char(letters[QRandomGenerator::system()->bounded(int(sizeof(letters) - 1))]);
    return key;
}

bool sameKey(QByteArrayView given, const QString& key) {
    const auto expected = key.toLatin1();
    if (given.size() != expected.size() || expected.isEmpty()) return false;
    unsigned difference = 0;
    for (qsizetype i = 0; i < given.size(); ++i) difference |= static_cast<unsigned char>(given[i] ^ expected[i]);
    return difference == 0;
}

bool isHome(const QHostAddress& address) {
    return address.isLoopback() || address.isPrivateUse() || address.isLinkLocal();
}
} // namespace

CompanionServer::CompanionServer(CompanionModel& model, QString pageDirectory, QString settingsFile, QObject* parent)
    : QObject(parent), model_(model), pages_(std::move(pageDirectory)), settings_(std::move(settingsFile)) {
    server_.setMaxPendingConnections(kMaxConnections);
    connect(&server_, &QTcpServer::newConnection, this, &CompanionServer::accept);
    unseen_.setSingleShot(true);
    unseen_.setInterval(8000);
    connect(&unseen_, &QTimer::timeout, this, [this] { seen_ = false; emit phoneSeenChanged(); });
    QFile file(settings_);
    if (file.open(QIODevice::ReadOnly)) {
        const auto saved = QJsonDocument::fromJson(file.readAll()).object();
        wanted_ = saved["on"].toBool();
        key_ = saved["key"].toString();
    }
    const bool usable = key_.size() == 10 && std::all_of(key_.begin(), key_.end(), [](QChar c) {
        return (c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('2') && c <= QLatin1Char('9'));
    });
    if (!usable) key_ = randomKey();
}

CompanionServer::~CompanionServer() {
    disconnect(&server_, nullptr, this, nullptr);
    server_.close();
}

void CompanionServer::save() const {
    QSaveFile file(settings_);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(QJsonObject{{"on", wanted_}, {"key", key_}}).toJson()) < 0 || !file.commit())
        log::warn("companion", "phone settings not saved");
}

void CompanionServer::restore() {
    if (wanted_) setOn(true);
}

void CompanionServer::setOn(bool on) {
    if (on == isOn()) return;
    problem_.clear();
    if (on) {
        host_ = lanAddress();
        if (host_.isEmpty()) {
            problem_ = QStringLiteral("This PC is not connected to a home network.");
        } else if (!server_.listen(QHostAddress::AnyIPv4, kPort) && !server_.listen(QHostAddress::AnyIPv4, 0)) {
            problem_ = QStringLiteral("The phone page could not start: ") + server_.errorString();
        }
        if (!problem_.isEmpty()) {
            log::warn("companion", std::format("phone page off: {}", problem_.toStdString()));
            emit changed();
            return;
        }
        // Not the address: the log must not hold the key.
        log::info("companion", std::format("phone page on, port {}", server_.serverPort()));
    } else {
        server_.close();
        log::info("companion", "phone page off");
    }
    wanted_ = on;
    save();
    emit changed();
}

void CompanionServer::newKey() {
    key_ = randomKey();
    save();
    emit changed();
}

QString CompanionServer::lanAddress() {
    if (const auto test = qEnvironmentVariable("VEYRA_TEST_COMPANION_HOST"); !test.isEmpty()) return test;
    // The address of the default route. Connecting a UDP socket only looks up the route:
    // nothing is sent (192.0.2.1 is a documentation address).
    QUdpSocket probe;
    probe.connectToHost(QHostAddress(QStringLiteral("192.0.2.1")), 9);
    if (probe.waitForConnected(200) && probe.localAddress().isPrivateUse()) return probe.localAddress().toString();
    for (const auto& adapter : QNetworkInterface::allInterfaces()) {
        const auto type = adapter.type();
        if (!(adapter.flags() & QNetworkInterface::IsUp) || (adapter.flags() & QNetworkInterface::IsLoopBack)
            || (type != QNetworkInterface::Ethernet && type != QNetworkInterface::Wifi)) continue;
        for (const auto& entry : adapter.addressEntries())
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && entry.ip().isPrivateUse()) return entry.ip().toString();
    }
    return {};
}

QString CompanionServer::address() const {
    return isOn() ? QStringLiteral("http://%1:%2/%3/").arg(host_).arg(server_.serverPort()).arg(key_) : QString();
}

QString CompanionServer::qrImage() const {
    const auto code = qr::encode(address().toStdString());
    if (!isOn() || code.size == 0) return {};
    constexpr int quiet = 4;
    QImage image(code.size + 2 * quiet, code.size + 2 * quiet, QImage::Format_RGB32);
    image.fill(Qt::white);
    for (int y = 0; y < code.size; ++y)
        for (int x = 0; x < code.size; ++x)
            if (code.at(x, y)) image.setPixel(x + quiet, y + quiet, qRgb(0, 0, 0));
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.scaled(image.size() * 8).save(&buffer, "PNG");
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
}

void CompanionServer::respond(QTcpSocket* socket, int status, const QByteArray& type, const QByteArray& body) {
    const char* reason = status == 200 ? "OK" : status == 204 ? "No Content" : status == 400 ? "Bad Request"
        : status == 404 ? "Not Found" : status == 408 ? "Request Timeout" : status == 413 ? "Content Too Large"
        : status == 503 ? "Service Unavailable" : "Error";
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
    if (!type.isEmpty()) head += "Content-Type: " + type + "\r\n";
    if (status != 204) head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
            "Content-Security-Policy: default-src 'none'; connect-src 'self'; script-src 'unsafe-inline'; "
            "style-src 'unsafe-inline'; img-src data:; base-uri 'none'; frame-ancestors 'none'\r\nConnection: close\r\n\r\n";
    socket->write(head + body);
    socket->disconnectFromHost();
}

void CompanionServer::accept() {
    while (auto* socket = server_.nextPendingConnection()) {
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        if (!isHome(socket->peerAddress())) { socket->abort(); continue; }
        if (connections_ >= kMaxConnections) { respond(socket, 503); continue; }
        ++connections_;
        connect(socket, &QTcpSocket::disconnected, this, [this] { --connections_; });
        socket->setReadBufferSize(kMaxHead + kMaxBody + 8);
        struct Pending { QByteArray bytes; bool finished = false; };
        auto pending = std::make_shared<Pending>();
        QTimer::singleShot(8000, socket, [socket, pending] {
            if (!pending->finished) { pending->finished = true; respond(socket, 408); }
        });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, pending] {
            if (pending->finished) return;
            pending->bytes += socket->readAll();
            const auto fail = [&](int status) { pending->finished = true; respond(socket, status); };
            const qsizetype end = pending->bytes.indexOf("\r\n\r\n");
            if (end > kMaxHead || (end < 0 && pending->bytes.size() > kMaxHead)) return fail(413);
            if (end < 0) return;
            const auto head = pending->bytes.left(end);
            qsizetype length = 0;
            for (const auto& raw : head.split('\n')) {
                const auto line = raw.trimmed();
                if (!line.toLower().startsWith("content-length:")) continue;
                bool ok = false;
                length = line.mid(15).trimmed().toLongLong(&ok);
                if (!ok || length < 0) return fail(400);
                if (length > kMaxBody) return fail(413);
            }
            if (pending->bytes.size() < end + 4 + length) return;
            pending->finished = true;
            answer(socket, head, pending->bytes.mid(end + 4, length));
        });
    }
}

void CompanionServer::answer(QTcpSocket* socket, const QByteArray& head, const QByteArray& body) {
    const auto start = head.left(head.indexOf('\r') < 0 ? head.size() : head.indexOf('\r')).split(' ');
    if (start.size() != 3 || !start[1].startsWith('/')) return respond(socket, 400);
    const auto& method = start[0];
    const qsizetype question = start[1].indexOf('?');
    const auto path = question < 0 ? start[1] : start[1].left(question);
    const auto query = question < 0 ? QByteArray() : start[1].mid(question + 1);
    const qsizetype slash = path.indexOf('/', 1);
    if (slash < 0 || !sameKey(QByteArrayView(path).sliced(1, slash - 1), key_)) return respond(socket, 404);
    const auto page = path.mid(slash + 1);

    if (!seen_) { seen_ = true; emit phoneSeenChanged(); }
    unseen_.start();
    const auto sendFile = [&](const QString& name, const QByteArray& type) {
        QFile file(pages_ + QLatin1Char('/') + name);
        if (!file.open(QIODevice::ReadOnly)) return respond(socket, 404);
        respond(socket, 200, type, file.readAll());
    };
    const auto sendState = [&] {
        respond(socket, 200, "application/json", QJsonDocument(model_.state()).toJson(QJsonDocument::Compact));
    };
    if (method == "GET" && page.isEmpty()) return sendFile(QStringLiteral("phone.html"), "text/html; charset=utf-8");
    if (method == "GET" && page == "leonida.json") return sendFile(QStringLiteral("leonida.json"), "application/json");
    if (method == "GET" && page == "leonida-map.json") return sendFile(QStringLiteral("leonida-map.json"), "application/json");
    if (method == "GET" && page == "state") {
        if (query == "r=" + QByteArray::number(model_.revision())) return respond(socket, 204);
        return sendState();
    }
    if (method == "POST" && page == "change") {
        const auto change = QJsonDocument::fromJson(body);
        if (!change.isObject() || !model_.apply(change.object())) return respond(socket, 400);
        return sendState();
    }
    respond(socket, 404);
}

} // namespace veyra::ui
