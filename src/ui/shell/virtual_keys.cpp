#include "virtual_keys.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <algorithm>

namespace tram::shell {
namespace {
constexpr int kKeys[] = {Qt::Key_A, Qt::Key_W, Qt::Key_S, Qt::Key_E, Qt::Key_D, Qt::Key_F, Qt::Key_T, Qt::Key_G, Qt::Key_Y, Qt::Key_H, Qt::Key_U, Qt::Key_J, Qt::Key_K, Qt::Key_O, Qt::Key_L, Qt::Key_P};
int noteOf(int key) { const auto it = std::find(std::begin(kKeys), std::end(kKeys), key); return it == std::end(kKeys) ? -1 : int(it - std::begin(kKeys)); }
bool typing(QWidget* w) {
  return qobject_cast<QLineEdit*>(w) || qobject_cast<QTextEdit*>(w) || qobject_cast<QPlainTextEdit*>(w) || qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QKeySequenceEdit*>(w) || qobject_cast<QComboBox*>(w);
}
}  // namespace

VirtualKeys::VirtualKeys(ArrangeState* s, QObject* parent) : QObject(parent), s_(s) {}

void VirtualKeys::set(bool on) {
  if (on == on_) return;
  on_ = on;
  if (on) qApp->installEventFilter(this); else { releaseAll(); qApp->removeEventFilter(this); }
  emit s_->flagsChanged();
  if (on) emit s_->message(tr("The keyboard plays notes: A to P. Z and X change octave, C and V velocity"));
}

void VirtualKeys::send(int status, int pitch, int velocity, const std::string& track) {
  // As a device of its own, so armed tracks record it and step input hears it; a selected track that is not listening
  // to devices gets it directly.
  s_->ctx->engine->command({{"op", "midiInput"}, {"status", status}, {"d1", pitch}, {"d2", velocity}});
  if (!track.empty()) s_->ctx->engine->command({{"op", "sendMidi"}, {"trackId", track}, {"status", status}, {"d1", pitch}, {"d2", velocity}});
}
void VirtualKeys::releaseAll() {
  for (const Down& k : std::as_const(down_)) send(0x80, k.pitch, 0, k.track);
  down_.clear();
}

bool VirtualKeys::eventFilter(QObject* o, QEvent* e) {
  if (e->type() == QEvent::ApplicationDeactivate) { releaseAll(); return false; }
  const bool press = e->type() == QEvent::KeyPress, release = e->type() == QEvent::KeyRelease, claim = e->type() == QEvent::ShortcutOverride;
  if ((!press && !release && !claim) || !o->isWidgetType()) return false;
  auto* k = static_cast<QKeyEvent*>(e);
  if (release && !k->isAutoRepeat() && down_.contains(k->key())) { const Down d = down_.take(k->key()); send(0x80, d.pitch, 0, d.track); return true; }
  if (release || (k->modifiers() & ~Qt::KeypadModifier) || QApplication::activeModalWidget() || QApplication::activePopupWidget() || typing(QApplication::focusWidget())) return false;
  const int n = noteOf(k->key());
  if (n < 0 && k->key() != Qt::Key_Z && k->key() != Qt::Key_X && k->key() != Qt::Key_C && k->key() != Qt::Key_V) return false;
  if (claim) { e->accept(); return true; }  // before any shortcut on the same letter
  if (k->isAutoRepeat() || down_.contains(k->key())) return true;
  if (n < 0) {
    if (k->key() == Qt::Key_Z || k->key() == Qt::Key_X) octave_ = std::clamp(octave_ + (k->key() == Qt::Key_X ? 1 : -1), 0, 8);
    else velocity_ = std::clamp(velocity_ + (k->key() == Qt::Key_V ? 10 : -10), 10, 127);
    emit s_->message(tr("Octave %1, velocity %2").arg(octave_).arg(velocity_));
    return true;
  }
  const int pitch = 12 * (octave_ + 1) + n;
  if (pitch > 127) return true;
  std::string track;
  for (const json& t : jx::arr(s_->p(), "tracks")) {
    const std::string kind = jx::s(t, "kind");
    if (s_->ctx->tracks.contains(jx::q(t, "id")) && (kind == "INSTRUMENT" || kind == "MIDI") && !jx::b(t, "recArm") && jx::s(t, "monitor", "AUTO") != "ON") { track = jx::s(t, "id"); break; }
  }
  down_.insert(k->key(), {pitch, track});
  send(0x90, pitch, velocity_, track);
  return true;
}
}  // namespace tram::shell
