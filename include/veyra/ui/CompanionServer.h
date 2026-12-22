#pragma once

#include <QObject>
#include <QTcpServer>
#include <QTimer>

class QTcpSocket;
namespace veyra::ui {

class CompanionModel;

// The companion on a phone or tablet in the same home network: a small page that reads and
// changes the same CompanionModel. Off until the player turns it on.
//
//   GET  /<key>/              the page
//   GET  /<key>/leonida.json  the location list
//   GET  /<key>/state?r=N     progress, or 204 while it is still revision N
//   POST /<key>/change        one change (CompanionModel::apply), answered with the progress
//
// Only private addresses are answered, and only with the random key from the QR code. The
// page can tick entries and nothing else: no other part of Veyra is reachable here.
class CompanionServer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool on READ isOn WRITE setOn NOTIFY changed)
    Q_PROPERTY(QString address READ address NOTIFY changed)
    Q_PROPERTY(QString qrImage READ qrImage NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(bool phoneSeen READ phoneSeen NOTIFY phoneSeenChanged)
public:
    // pageDirectory holds phone.html and leonida.json; settingsFile keeps on/off and the key,
    // so a page saved on the phone's home screen keeps working.
    CompanionServer(CompanionModel& model, QString pageDirectory, QString settingsFile, QObject* parent = nullptr);
    ~CompanionServer() override;

    bool isOn() const { return server_.isListening(); }
    void setOn(bool on);
    // Starts again after a restart when it was left on.
    void restore();
    QString address() const;
    QString qrImage() const;
    QString problem() const { return problem_; }
    bool phoneSeen() const { return seen_; }
    Q_INVOKABLE void newKey();
    quint16 port() const { return server_.serverPort(); }
    QString key() const { return key_; }

signals:
    void changed();
    void phoneSeenChanged();

private:
    void accept();
    void answer(QTcpSocket* socket, const QByteArray& head, const QByteArray& body);
    static void respond(QTcpSocket* socket, int status, const QByteArray& type = {}, const QByteArray& body = {});
    void save() const;
    static QString lanAddress();

    CompanionModel& model_;
    QString pages_, settings_, key_, host_, problem_;
    bool wanted_ = false, seen_ = false;
    int connections_ = 0;
    QTcpServer server_;
    QTimer unseen_;
};

} // namespace veyra::ui
