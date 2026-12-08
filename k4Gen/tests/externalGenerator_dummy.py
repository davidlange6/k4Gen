"""
Test ExternalGeneratorTool with a shell script standing in for the generator.

    k4run externalGenerator_dummy.py [--externalMode File|Fifo] [--dummyExitCode N]
                                     [--dummyEvents N] [--jobs N] [--output file.root]

--dummyExitCode and --dummyEvents may contain the tool's placeholders, e.g. {jobIndex}.
"""

import os

from Gaudi.Configuration import INFO
from Configurables import EventDataSvc, ExternalGeneratorTool, GenAlg, HepMCToEDMConverter
from edm4hep import labels as e4_labels
from k4FWCore import ApplicationMgr, IOSvc
from k4FWCore.parseArgs import parser

parser.add_argument("--externalMode", default="File", choices=["File", "Fifo"])
parser.add_argument("--dummyExitCode", default="0", help="Exit code of the dummy generator")
parser.add_argument("--dummyEvents", default="{nEvents}", help="Number of events the dummy writes")
parser.add_argument("--jobs", type=int, default=1, help="Number of parallel generator jobs")
parser.add_argument("--output", default=None)
args = parser.parse_known_args()[0]

dummy = ExternalGeneratorTool("DummyGenerator")
dummy.Executable = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dummy_generator.sh")
dummy.Arguments = [args.dummyEvents, "{seed}", "{outputFile}", args.dummyExitCode]
dummy.OutputFile = f"dummy_events_{args.externalMode}.hepmc"
dummy.Mode = args.externalMode
dummy.GeneratorName = "DummyGenerator"
dummy.GeneratorVersion = "1.0"
dummy.NumberOfJobs = args.jobs
# Keep the dummy's event numbers (seed * 1000 + i): the check script uses them to tell the jobs apart
dummy.RenumberEvents = False

generator = GenAlg("DummyGen")
generator.SignalProvider = dummy
generator.hepmc.Path = "hepmc"

hepmc_converter = HepMCToEDMConverter()
hepmc_converter.hepmc.Path = "hepmc"
hepmc_converter.hepmcStatusList = []
hepmc_converter.GenParticles.Path = e4_labels.MCParticles
hepmc_converter.EventHeader.Path = e4_labels.EventHeader

iosvc = IOSvc()
iosvc.Output = args.output or f"output_dummy_{args.externalMode}{'_jobs' + str(args.jobs) if args.jobs > 1 else ''}.root"
iosvc.outputCommands = ["keep *"]

ApplicationMgr(
    TopAlg=[generator, hepmc_converter],
    EvtSel="NONE",
    EvtMax=10,
    ExtSvc=[EventDataSvc("EventDataSvc")],
    OutputLevel=INFO,
)
