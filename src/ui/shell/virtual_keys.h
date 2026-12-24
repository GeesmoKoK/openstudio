// The computer keyboard as a MIDI keyboard: A W S E D F ... play, Z X change octave, C V the velocity.
#pragma once
#include <QHash>
#include <QObject>
#include "ui/arrange/state.h"

namespace tram::shell {
class VirtualKeys : public QObject {
  Q_OBJECT
 public:
  explicit VirtualKeys(ArrangeState* s, QObject* parent);
  bool on() const { return on_; }
  void set(bool on);

 protected:
  bool eventFilter(QObject* o, QEvent* e) override;

 private:
  void send(int status, int pitch, int velocity, const std::string& track);
  void releaseAll();
  ArrangeState* s_;
  bool on_ = false;
  int octave_ = 4, velocity_ = 100;
  struct Down { int pitch; std::string track; };
  QHash<int, Down> down_;  // by key: the note-off goes where the note-on went, whatever is selected by then
};
}  // namespace tram::shell
