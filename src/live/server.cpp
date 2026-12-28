#include "server.h"
#include <QFile>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QTcpSocket>
#include <algorithm>
#include <cmath>

static void resources() { Q_INIT_RESOURCE(live_web); }  // in a static library nobody does it by itself

namespace tram::live {
namespace {
constexpr int kMostHead = 16 * 1024, kMostBody = 256 * 1024, kMostClients = 64, kBehind = 512 * 1024;
QByteArray fresh() { QByteArray b(24, 0); for (char& c : b) c = char(QRandomGenerator::system()->bounded(256)); return b.toHex(); }
QByteArray token() {
  QSettings s;
  QByteArray t = s.value("live/token").toByteArray();
  if (t.size() < 32) s.setValue("live/token", t = fresh());
  return t;
}
// Only by an address or a name of this computer: a page from elsewhere whose name was made to point here is refused
bool ours(QByteArray host) {
  host = host.toLower();
  if (host.startsWith('[')) host = host.mid(1, host.indexOf(']') - 1);
  else if (const qsizetype i = host.lastIndexOf(':'); i >= 0) host = host.left(i);
  const QByteArray me = QSysInfo::machineHostName().toLower().toUtf8(), first = me.split('.')[0];
  return !QHostAddress(QString::fromLatin1(host)).isNull() || host == "localhost" || host == me || (!first.isEmpty() && (host == first || host == first + ".local" || host == first + ".lan" || host == first + ".home"));
}
// The page builds HTML out of names, and a session may come from anybody: what HTML would understand is written another way
QString plain(QString t) {
  t = t.simplified().replace('<', QChar(0x2039)).replace('>', QChar(0x203a)).replace('"', QChar(0x201d)).replace('\'', QChar(0x2019)).replace('`', QChar(0x2019));
  static const QRegularExpression entity("&(?=[#A-Za-z])");
  return t.replace(entity, QStringLiteral("&\u200b"));
}
QByteArray text(const json& j) { return QByteArray::fromStdString(j.dump(-1, ' ', false, json::error_handler_t::replace)); }
}  // namespace

Server::Server(Director* d, QObject* parent) : QObject(parent), d_(d) {
  resources();
  net_.setMaxPendingConnections(kMostClients);
  connect(&net_, &QTcpServer::newConnection, this, [this] {
    while (QTcpSocket* s = net_.nextPendingConnection()) {
      connect(s, &QTcpSocket::disconnected, this, [this, s] { asked_.remove(s); if (watching_.removeAll(s)) emit changed(); s->deleteLater(); });
      if (net_.findChildren<QTcpSocket*>().size() > kMostClients) {s->abort(); continue; }  // also those that are being closed
      asked_[s] = {};
      connect(s, &QTcpSocket::readyRead, this, [this, s] { read(s); });
      QTimer::singleShot(20000, s, [this, s] { if (!watching_.contains(s)) s->abort(); });  // whoever does not finish asking, or taking the answer
    }
  });
  connect(d, &Director::listChanged, this, &Server::list);
  connect(d, &Director::moved, this, &Server::state);
  beat_.setInterval(100);
  connect(&beat_, &QTimer::timeout, this, [this] { if (!watching_.isEmpty() && (told_.elapsed() > 900 || text(now()) != last_)) state(); });
}
bool Server::start(quint16 port, QString* error) {
  stop();
  if (!net_.listen(QHostAddress::Any, port)) { *error = net_.errorString(); return false; }
  told_.start();
  beat_.start();
  emit changed();
  return true;
}
void Server::stop() {
  if (!running()) return;
  net_.close();
  beat_.stop();
  for (QTcpSocket* s : net_.findChildren<QTcpSocket*>()) s->abort();
  emit changed();
}
QStringList Server::addresses() const {
  std::vector<std::pair<int, QString>> l;
  for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
    if (!(i.flags() & QNetworkInterface::IsUp) || !(i.flags() & QNetworkInterface::IsRunning) || (i.flags() & QNetworkInterface::IsLoopBack)) continue;
    int rank = i.type() == QNetworkInterface::Wifi ? 0 : i.type() == QNetworkInterface::Ethernet ? 1 : 2;
    for (const char* k : {"docker", "br-", "virbr", "veth", "vEthernet"}) if (i.name().startsWith(k) || i.humanReadableName().startsWith(k)) rank = 9;  // of virtual machines
    for (const QNetworkAddressEntry& a : i.addressEntries()) if (a.ip().protocol() == QAbstractSocket::IPv4Protocol && !a.ip().isLinkLocal()) l.emplace_back(rank, QStringLiteral("http://%1:%2").arg(a.ip().toString()).arg(port()));
  }
  std::stable_sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  QStringList out;
  for (const auto& [r, a] : l) if (r < 9 || out.isEmpty()) out << a;
  return out.isEmpty() ? QStringList{QStringLiteral("http://127.0.0.1:%1").arg(port())} : out;
}
QString Server::pin() { return QSettings().value("live/pin").toString(); }
void Server::setPin(const QString& p) { if (p == pin()) return; QSettings s; s.setValue("live/pin", p); s.setValue("live/token", fresh()); }

void Server::read(QTcpSocket* s) {
  auto it = asked_.find(s);
  if (it == asked_.end()) { s->readAll(); return; }
  *it += s->read(kMostHead + kMostBody + 1 - it->size());
  const qsizetype end = it->indexOf("\r\n\r\n");
  if (end < 0) { if (it->size() > kMostHead) reply(s, 431, "text/plain", {}); return; }
  Request r;
  const QList<QByteArray> lines = it->left(end).split('\n');
  const QList<QByteArray> first = lines[0].trimmed().split(' ');
  if (first.size() != 3) { reply(s, 400, "text/plain", {}); return; }
  r.method = first[0];
  r.path = first[1].split('?')[0];
  for (qsizetype i = 1; i < lines.size(); ++i) if (const qsizetype c = lines[i].indexOf(':'); c > 0) r.head[lines[i].left(c).trimmed().toLower()] = lines[i].mid(c + 1).trimmed();
  bool ok = true;
  const qsizetype length = r.head.contains("content-length") ? r.head["content-length"].toLongLong(&ok) : 0;
  if (!ok || length < 0 || r.head.contains("transfer-encoding")) { reply(s, 400, "text/plain", {}); return; }
  if (length > kMostBody || end > kMostHead) { reply(s, 413, "text/plain", {}); return; }
  if (it->size() < end + 4 + length) return;
  r.body = it->mid(end + 4, length);
  answer(s, r);
}
void Server::reply(QTcpSocket* s, int code, const char* type, const QByteArray& body, bool only) {
  asked_.remove(s);
  static const QHash<int, QByteArray> says{{200, "OK"}, {400, "Bad Request"}, {403, "Forbidden"}, {404, "Not Found"}, {405, "Method Not Allowed"}, {409, "Conflict"}, {413, "Content Too Large"}, {429, "Too Many Requests"}, {431, "Request Header Fields Too Large"}};
  s->write("HTTP/1.1 " + QByteArray::number(code) + ' ' + says[code] + "\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size()) +
           "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nContent-Security-Policy: default-src 'self' 'unsafe-inline'; img-src 'self' data:; object-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n");
  if (!only) s->write(body);
  s->disconnectFromHost();  // once all is sent
}
void Server::answer(QTcpSocket* s, const Request& r) {
  if (!ours(r.head["host"])) { reply(s, 403, "text/plain", "Open this page by the address of the computer.\n"); return; }
  if (r.method == "POST") {
    // A page of another site cannot send this header without asking first, and nobody answers that here
    if (!r.head.contains("x-openstudio")) { reply(s, 403, "text/plain", {}); return; }
    const json c = json::parse(r.body.toStdString(), nullptr, false);
    if (!c.is_object()) { reply(s, 400, "text/plain", {}); return; }
    if (r.path == "/login") {
      if (locked_.isValid() && locked_.elapsed() < 30000) { reply(s, 429, "text/plain", {}); return; }
      locked_.invalidate();
      if (!pin().isEmpty() && jx::q(c, "pin") != pin()) {
        if (!jx::s(c, "pin").empty() && ++wrong_ >= 5) { wrong_ = 0; locked_.start(); }
        reply(s, 403, "text/plain", {});
        return;
      }
      wrong_ = 0;
      reply(s, 200, "application/json", text({{"token", token().toStdString()}}));
    } else if (r.path == "/command") {
      if (r.head["x-openstudio"] != token()) { reply(s, 403, "text/plain", {}); return; }
      reply(s, d_->command(c) ? 200 : 409, "application/json", "{}");
    } else reply(s, 404, "text/plain", {});
    return;
  }
  if (r.method != "GET" && r.method != "HEAD") { reply(s, 405, "text/plain", {}); return; }
  if (r.path == "/events" && r.method == "GET") {
    asked_.remove(s);
    watching_ << s;
    s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
    s->write("data: " + text(listing()) + "\n\ndata: " + text(now()) + "\n\n");
    emit changed();
    return;
  }
  static const QHash<QByteArray, std::pair<const char*, const char*>> files{{"/", {":/live/ReaSet.html", "text/html; charset=utf-8"}}, {"/main.js", {":/live/main.js", "text/javascript; charset=utf-8"}},
      {"/openstudio.js", {":/live/openstudio.js", "text/javascript; charset=utf-8"}}, {"/Sortable.min.js", {":/live/Sortable.min.js", "text/javascript; charset=utf-8"}}, {"/LICENSE", {":/live/LICENSE", "text/plain; charset=utf-8"}}};
  const auto f = files.find(r.path);
  QFile file(f == files.end() ? QString() : QString::fromLatin1(f->first));
  if (f == files.end() || !file.open(QIODevice::ReadOnly)) { reply(s, 404, "text/plain", {}); return; }
  reply(s, 200, f->second, file.readAll(), r.method == "HEAD");
}

json Server::listing() const {
  json l = {{"name", name ? plain(name()).toStdString() : std::string()}, {"queue", d_->option("queue")}, {"autoStop", d_->option("autoStop")}, {"songs", json::array()}};
  QSet<QString> names;  // the page goes by them
  auto once = [&](QString n) { n = plain(n); while (names.contains(n)) n += QChar(0x200b); names << n; return n.toStdString(); };
  for (int i = 0; i < int(d_->songs().size()); ++i) {
    const Song& k = d_->songs()[size_t(i)];
    const double a = d_->seconds(k.a), b = d_->seconds(k.b);
    const std::string how = jx::s(d_->item(i), "atEnd");
    json s = {{"id", k.id.toStdString()}, {"name", once(k.name)}, {"start", a}, {"end", b}, {"color", 0}, {"skip", d_->flag(i, -1, "skip")}, {"loop", d_->flag(i, -1, "loop")},
              {"atEnd", how.empty() ? "auto" : how}, {"wait", jx::d(d_->item(i), "wait", 5)}, {"sections", json::array()}};
    for (int x = 0; x < int(k.sections.size()); ++x) {
      const Part& c = k.sections[size_t(x)];
      const double from = d_->seconds(c.a);
      double to = d_->seconds(c.b);
      if (to - from >= b - a - .001) to = b - .002;  // as long as the song it would be taken for another
      s["sections"].push_back({{"id", c.id.toStdString()}, {"name", plain(c.name).toStdString()}, {"start", from}, {"end", to}, {"color", int(c.color & 0xffffff)}, {"skip", d_->flag(i, x, "skip")}, {"loop", d_->flag(i, x, "loop")}});
    }
    l["songs"].push_back(std::move(s));
  }
  return l;
}
json Server::now() const {
  return {{"playing", d_->playing()}, {"seconds", std::round(d_->seconds(d_->position()) * 1000) / 1000}, {"queued", d_->queued().toStdString()}, {"waiting", std::ceil(d_->waiting())}};
}
void Server::tell(const QByteArray& j) {
  for (QTcpSocket* s : QList<QTcpSocket*>(watching_)) {
    if (s->bytesToWrite() > kBehind) s->abort();  // gone without a word; if not, it comes back by itself
    else s->write("data: " + j + "\n\n");
  }
}
void Server::list() { if (!watching_.isEmpty()) tell(text(listing())); }
void Server::state() { told_.restart(); last_ = text(now()); if (!watching_.isEmpty()) tell(last_); }
}  // namespace tram::live
