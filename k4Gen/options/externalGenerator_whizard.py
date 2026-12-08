"""
Run Whizard as an external process with ExternalGeneratorTool and convert its HepMC3
output to EDM4hep: e+e- -> mu+mu- at 240 GeV.

    k4run externalGenerator_whizard.py [--externalMode File|Fifo] [--jobs N] [--output file.root]

File mode runs Whizard to completion before the first event and then reads its output;
Fifo mode reads the events through a named pipe while Whizard writes them. With --jobs N
the events are split over N Whizard processes running in parallel, with seeds seed, seed+1, ...
"""

import os

from Gaudi.Configuration import INFO
from Configurables import EventDataSvc, ExternalGeneratorTool, GenAlg, HepMCToEDMConverter
from edm4hep import labels as e4_labels
from k4FWCore import ApplicationMgr, IOSvc
from k4FWCore.parseArgs import parser

parser.add_argument("--externalMode", default="File", choices=["File", "Fifo"], help="How to read Whizard's output")
parser.add_argument("--output", default=None, help="EDM4hep output file")
parser.add_argument("--seed", type=int, default=12345, help="Whizard random seed")
parser.add_argument("--jobs", type=int, default=1, help="Number of Whizard processes to run in parallel")
args = parser.parse_known_args()[0]

k4gen_data = os.environ.get("K4GEN", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data"))

whizard = ExternalGeneratorTool("Whizard")
# k4gen-run-whizard <nEvents> <seed> <outputFile> <template>
whizard.Executable = "k4gen-run-whizard"
whizard.Arguments = ["{nEvents}", "{seed}", "{outputFile}", os.path.join(k4gen_data, "whizard_ee_mumu.sin.in")]
whizard.OutputFile = f"whizard_events_{args.externalMode}.hepmc"
whizard.Mode = args.externalMode
whizard.Seed = args.seed
whizard.GeneratorName = "Whizard"
whizard.LogFile = f"whizard_{args.externalMode}.log"
whizard.NumberOfJobs = args.jobs

generator = GenAlg("WhizardGen")
generator.SignalProvider = whizard
generator.hepmc.Path = "hepmc"

hepmc_converter = HepMCToEDMConverter()
hepmc_converter.hepmc.Path = "hepmc"
hepmc_converter.hepmcStatusList = []
hepmc_converter.GenParticles.Path = e4_labels.MCParticles
hepmc_converter.EventHeader.Path = e4_labels.EventHeader

iosvc = IOSvc()
iosvc.Output = args.output or f"output_whizard_{args.externalMode}{'_jobs' + str(args.jobs) if args.jobs > 1 else ''}.root"
iosvc.outputCommands = ["keep *"]

ApplicationMgr(
    TopAlg=[generator, hepmc_converter],
    EvtSel="NONE",
    EvtMax=10,
    ExtSvc=[EventDataSvc("EventDataSvc")],
    OutputLevel=INFO,
)
