#ifndef GENERATION_HEPMCUNITSHELPER_H
#define GENERATION_HEPMCUNITSHELPER_H

#include "HepMC3/GenEvent.h"
#include "HepMC3/GenParticle.h"
#include "HepMC3/GenVertex.h"
#include "HepMC3/Units.h"

namespace k4Gen {

/// Convert an event read from a file to GeV and mm, the units used by the rest of k4Gen.
/// GenEvent::set_units does not convert the event position (root vertex), so do it by hand.
inline void normaliseUnits(HepMC3::GenEvent& event) {
  auto eventPos = event.event_pos();
  HepMC3::Units::convert(eventPos, event.length_unit(), HepMC3::Units::MM);
  event.set_units(HepMC3::Units::GEV, HepMC3::Units::MM);
  if (!event.beams().empty()) {
    event.beams().front()->production_vertex()->set_position(eventPos);
  }
}

} // namespace k4Gen

#endif // GENERATION_HEPMCUNITSHELPER_H
