#ifndef GENERATION_IHEPMCPROVIDERTOOL_H
#define GENERATION_IHEPMCPROVIDERTOOL_H

#include "GaudiKernel/IAlgTool.h"

namespace HepMC3 {
class GenEvent;
}

/**
 *
 *  Abstract interface to generators and other components that produce HepMC data.
 *
 */

class IHepMCProviderTool : virtual public IAlgTool {
public:
  DeclareInterfaceID(IHepMCProviderTool, 3, 1);

  virtual StatusCode getNextEvent(HepMC3::GenEvent&) = 0;

  /// Called by GenAlg::finalize(): after the event loop, but before the output file and its
  /// metadata are written. The place for metadata (k4FWCore::putParameter) that is only known at
  /// the end of the run: tools are finalized only after the output has been written, and k4FWCore
  /// refuses metadata during the event loop. Default: nothing.
  virtual StatusCode putMetadata() { return StatusCode::SUCCESS; }
};

#endif // GENERATION_IHEPMCPROVIDERTOOL_H
