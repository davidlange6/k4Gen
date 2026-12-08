"""
Run KKMCee as an external process with ExternalGeneratorTool and convert its HepMC3
output to EDM4hep: e+e- -> mu+mu-(gamma) at the Z pole by default.

    k4run externalGenerator_kkmc.py [--externalMode File|Fifo] [--jobs N]
                                    [--flavour Mu|Tau|UDS|C|B|Hadrons] [--ecms GeV] [--output file.root]

KKMCee events carry several weights (nominal plus CEEX variations): they end up in the
EventHeader, their names in the EventWeightNames metadata. With --jobs N the events are split
over N KKMCee processes running in parallel, with seeds seed, seed+1, ...
"""

from Gaudi.Configuration import INFO
from Configurables import EventDataSvc, ExternalGeneratorTool, GenAlg, HepMCToEDMConverter
from edm4hep import labels as e4_labels
from k4FWCore import ApplicationMgr, IOSvc
from k4FWCore.parseArgs import parser

parser.add_argument("--externalMode", default="File", choices=["File", "Fifo"], help="How to read KKMCee's output")
parser.add_argument("--jobs", type=int, default=1, help="Number of KKMCee processes to run in parallel")
parser.add_argument("--flavour", default="Mu", help="Final state, KKMCee -f option (Mu, Tau, UDS, C, B, Hadrons)")
parser.add_argument("--ecms", default="91.2", help="Centre-of-mass energy in GeV")
parser.add_argument("--seed", type=int, default=4711, help="KKMCee random seed")
parser.add_argument("--output", default=None, help="EDM4hep output file")
args = parser.parse_known_args()[0]

kkmc = ExternalGeneratorTool("KKMCee")
# k4gen-run-kkmc <nEvents> <seed> <outputFile> [KKMCee options]
kkmc.Executable = "k4gen-run-kkmc"
kkmc.Arguments = ["{nEvents}", "{seed}", "{outputFile}", "-f", args.flavour, "-e", args.ecms]
kkmc.OutputFile = f"kkmc_events_{args.externalMode}.hepmc"
kkmc.Mode = args.externalMode
kkmc.NumberOfJobs = args.jobs
kkmc.Seed = args.seed
kkmc.GeneratorName = "KKMCee"
kkmc.LogFile = f"kkmc_{args.externalMode}.log"

generator = GenAlg("KKMCeeGen")
generator.SignalProvider = kkmc
generator.hepmc.Path = "hepmc"

hepmc_converter = HepMCToEDMConverter()
hepmc_converter.hepmc.Path = "hepmc"
hepmc_converter.hepmcStatusList = []
hepmc_converter.GenParticles.Path = e4_labels.MCParticles
hepmc_converter.EventHeader.Path = e4_labels.EventHeader
hepmc_converter.runNumber = 42

suffix = f"_jobs{args.jobs}" if args.jobs > 1 else ""
iosvc = IOSvc()
iosvc.Output = args.output or f"output_kkmc_{args.externalMode}{suffix}.root"
iosvc.outputCommands = ["keep *"]

ApplicationMgr(
    TopAlg=[generator, hepmc_converter],
    EvtSel="NONE",
    EvtMax=10,
    ExtSvc=[EventDataSvc("EventDataSvc")],
    OutputLevel=INFO,
)
