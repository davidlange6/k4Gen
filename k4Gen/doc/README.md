
FCCSW Generation Package Documentation
--------------------------------------


The Generation package consists of framework components and utilities to provide the input to the detector simulation stage of the software.
The currently available implementations are sparse and will not cover every usecase -- an effort is underway to refactor generic parts of the software of LHC experiments, but the current code illustrates the use of the event store and other framework features. The most basic usecases -- i/o from a HepMC-file, a particle gun and an interface to the Pythia event generator -- are nonetheless available. Refer to the doxygen pages and examples for details.



### Running an external generator: `ExternalGeneratorTool`

`ExternalGeneratorTool` runs an event generator such as Whizard as a separate process and passes its events into the k4Gen chain (`GenAlg` → `HepMCToEDMConverter` → EDM4hep). It can wait for the generator to finish (`File` mode) or stream the events through a named pipe (`Fifo` mode), and can split the events over several generator processes running in parallel (`NumberOfJobs`). The generators' CPU time, which Gaudi's own timing does not include, is logged and stored in the output metadata. See [ExternalGenerator.md](ExternalGenerator.md) for configuration, the Whizard and KKMCee examples and how to write a wrapper for another generator.
