#include "owner_link.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>
#include <QTimer>

namespace opentm::tm_tray {

static constexpr int retry_ms = 100;

owner_link::owner_link(QObject* parent) : QObject(parent), retry_(new QTimer(this)) {
    retry_->setSingleShot(true);
    retry_->setInterval(retry_ms);
    connect(retry_, &QTimer::timeout, this, &owner_link::try_once);
}

owner_link::~owner_link() { release(); }

void owner_link::claim(quint16 port) {
    release();
    port_ = port;
    try_once();
}

void owner_link::release() {
    retry_->stop();
    owned_ = false;
    buf_.clear();
    if (!socket_) return;
    socket_->disconnect(this);
    socket_->abort();
    socket_->deleteLater();
    socket_ = nullptr;
}

void owner_link::try_once() {
    release();
    socket_ = new QTcpSocket(this);
    connect(socket_, &QTcpSocket::connected, this, [this] {
        socket_->write(QJsonDocument(QJsonObject{{"id", 1}, {"method", "server.own"}}).toJson(QJsonDocument::Compact));
        socket_->write("\n");
    });
    connect(socket_, &QTcpSocket::readyRead, this, &owner_link::on_ready_read);
    // refused while the server is not listening yet, or closed before it answered
    connect(socket_, &QTcpSocket::stateChanged, this, [this](QAbstractSocket::SocketState s) {
        if (s != QAbstractSocket::UnconnectedState) return;
        owned_ = false;
        retry_->start();
    });
    socket_->connectToHost(QHostAddress::LocalHost, port_);
}

void owner_link::on_ready_read() {
    buf_ += socket_->readAll();   // the server sends its events here as well
    int nl;
    while ((nl = buf_.indexOf('\n')) >= 0) {
        const auto line = buf_.left(nl);
        buf_.remove(0, nl + 1);
        if (owned_) continue;
        const auto reply = QJsonDocument::fromJson(line).object();
        if (reply.value("id").toInt() != 1 || reply.contains("event")) continue;
        if (!reply.value("ok").toBool()) {
            const auto error = reply.value("error").toString();
            release();   // asking again would not change the answer
            emit refused(error);
            return;
        }
        owned_ = true;
        emit claimed();
    }
}

} // namespace opentm::tm_tray
