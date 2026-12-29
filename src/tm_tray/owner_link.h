#pragma once

#include <QByteArray>
#include <QObject>

class QTcpSocket;
class QTimer;

namespace opentm::tm_tray {

// Holds the connection that owns the session server: a server started with
// --exit-with-owner quits when it closes, however this process ends. The server
// needs a moment before it listens, so this tries until the server confirms.
class owner_link : public QObject {
    Q_OBJECT
public:
    explicit owner_link(QObject* parent = nullptr);
    ~owner_link() override;

    void claim(quint16 port);
    void release();
    bool owned() const { return owned_; }

signals:
    void claimed();
    void refused(QString error);

private:
    void try_once();
    void on_ready_read();

    QTcpSocket* socket_ = nullptr;
    QTimer*     retry_  = nullptr;
    QByteArray  buf_;
    quint16     port_   = 0;
    bool        owned_  = false;
};

} // namespace opentm::tm_tray
