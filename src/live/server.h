// The web page to play from a phone or a tablet: ReaSet (src/live/web), talking to the Director.
// Anyone on the network can look. To command, a device has to ask for a token, with the PIN if there is one.
#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QTcpServer>
#include "director.h"

class QTcpSocket;
namespace tram::live {
class Server : public QObject {
  Q_OBJECT
 public:
  Server(Director* d, QObject* parent);
  ~Server() override { stop(); }
  bool start(quint16 port, QString* error);        // 0: any that is free
  void stop();
  bool running() const { return net_.isListening(); }
  quint16 port() const { return net_.serverPort(); }
  QStringList addresses() const;                   // http://..., the most likely one first
  int watching() const { return int(watching_.size()); }
  static QString pin();
  static void setPin(const QString& pin);          // whoever was in has to enter the new one
  std::function<QString()> name;                   // of the session

 signals:
  void changed();                                  // on, off, or somebody came or left

 private:
  struct Request { QByteArray method, path, body; QHash<QByteArray, QByteArray> head; };
  void read(QTcpSocket* s);
  void answer(QTcpSocket* s, const Request& r);
  void reply(QTcpSocket* s, int code, const char* type, const QByteArray& body, bool only = false);  // only: the head
  void list();
  void state();
  void tell(const QByteArray& json);
  json listing() const;
  json now() const;
  Director* d_;
  QTcpServer net_;
  QTimer beat_;
  QHash<QTcpSocket*, QByteArray> asked_;           // what each has sent so far
  QList<QTcpSocket*> watching_;
  QByteArray last_;
  QElapsedTimer told_, locked_;
  int wrong_ = 0;
};
}  // namespace tram::live
