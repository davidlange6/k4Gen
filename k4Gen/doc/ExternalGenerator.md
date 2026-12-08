Running an external generator with ExternalGeneratorTool
=======================================================

- [Overview](#overview)
- [Quick start: Whizard](#quick-start-whizard)
- [Example: KKMCee](#example-kkmcee)
- [Modes: File and Fifo](#modes-file-and-fifo)
- [Parallel jobs](#parallel-jobs)
- [Configuration](#configuration)
- [Writing a wrapper for another generator](#writing-a-wrapper-for-another-generator)
- [Error handling](#error-handling)
- [CPU time of the generators](#cpu-time-of-the-generators)
- [Tests](#tests)
- [Implementation notes](#implementation-notes)
- [Limitations and possible extensions](#limitations-and-possible-extensions)

Overview
--------

`ExternalGeneratorTool` starts an event generator as a separate process and passes the events it writes into the
k4Gen chain. With it, generators that have no Gaudi interface (Whizard, KKMCee, MadGraph, ...) can be run directly from a
`k4run` job, without a separate step that writes a file to read back in later. The design follows
`ExternalLHEProducer` in CMSSW.

```
k4run job
  GenAlg
    SignalProvider = ExternalGeneratorTool ──spawn──▶ generator process (e.g. k4gen-run-whizard)
                         ▲                                      │
                         └──── reads events (HepMC3 / LHEF) ◀───┘  OutputFile (file or named pipe)
  HepMCToEDMConverter ──▶ edm4hep::MCParticleCollection, EventHeader
  IOSvc ──▶ EDM4hep ROOT file
```

The tool implements `IHepMCProviderTool`, so it takes the place of `HepMCFileReader` or `PythiaInterface` anywhere
a HepMC provider is used. The generator can write any format that HepMC3 reads: HepMC3 ascii, HepMC2 ascii or LHEF.

Quick start: Whizard
--------------------

The repository has a complete example that generates e+e- → μ+μ- at 240 GeV with Whizard and writes EDM4hep:

```sh
k4run $K4GEN/examples/externalGenerator_whizard.py                       # File mode
k4run $K4GEN/examples/externalGenerator_whizard.py --externalMode Fifo   # stream through a named pipe
```

This writes `output_whizard_<mode>.root` (10 events) and puts Whizard's own output in `whizard_<mode>.log`.

The pieces of the example are:

| File | Purpose |
| ---- | ------- |
| `options/externalGenerator_whizard.py` | The job: `ExternalGeneratorTool` → `GenAlg` → `HepMCToEDMConverter` → `IOSvc` |
| `scripts/k4gen-run-whizard` | Wrapper script: fills the steering template, runs Whizard in a scratch directory |
| `data/whizard_ee_mumu.sin.in` | Whizard steering template with `@NEVENTS@`, `@SEED@`, `@SAMPLE@` placeholders |

The tool configuration in the job:

```python
from Configurables import ExternalGeneratorTool, GenAlg

whizard = ExternalGeneratorTool("Whizard")
whizard.Executable = "k4gen-run-whizard"
whizard.Arguments = ["{nEvents}", "{seed}", "{outputFile}",
                     os.path.join(os.environ["K4GEN"], "whizard_ee_mumu.sin.in")]
whizard.OutputFile = "whizard_events.hepmc"
whizard.Mode = "Fifo"
whizard.Seed = 12345
whizard.GeneratorName = "Whizard"
whizard.LogFile = "whizard.log"

generator = GenAlg("WhizardGen")
generator.SignalProvider = whizard
generator.hepmc.Path = "hepmc"
```

To use a different process, copy `whizard_ee_mumu.sin.in`, change the process definition, and point the last
argument at the new file. The template must keep `$sample = "@SAMPLE@"` and `sample_format = hepmc`. Keep
`?write_raw = false` too, otherwise Whizard leaves a `.evx` file next to the output.

Example: KKMCee
---------------

The second example runs KKMCee, by default e+e- → μ+μ-(γ) at the Z pole:

```sh
k4run $K4GEN/examples/externalGenerator_kkmc.py                                   # File mode
k4run $K4GEN/examples/externalGenerator_kkmc.py --externalMode Fifo --jobs 4      # 4 parallel KKMCee processes, streamed
k4run $K4GEN/examples/externalGenerator_kkmc.py --flavour Tau --ecms 91.2         # other final states: Mu|Tau|UDS|C|B|Hadrons
```

| File | Purpose |
| ---- | ------- |
| `options/externalGenerator_kkmc.py` | The job: `ExternalGeneratorTool` → `GenAlg` → `HepMCToEDMConverter` (with `EventHeader`) → `IOSvc` |
| `scripts/k4gen-run-kkmc` | Wrapper: runs the `KKMCee` script from the stack in a scratch directory with `-n`, `-s`, `-o` set from the tool |

```python
kkmc = ExternalGeneratorTool("KKMCee")
kkmc.Executable = "k4gen-run-kkmc"
# k4gen-run-kkmc <nEvents> <seed> <outputFile> [KKMCee options]
kkmc.Arguments = ["{nEvents}", "{seed}", "{outputFile}", "-f", "Mu", "-e", "91.2"]
kkmc.OutputFile = "kkmc_events.hepmc"
```

Any `KKMCee` option can follow the first three arguments, including `-c my_config.input` for a full KKMC steering
file. The wrapper turns the paths given with `-c` and `--tauopt` into absolute ones, because KKMCee runs in the scratch
directory. That directory is removed afterwards; set `K4GEN_KEEP_KKMC_WORKDIR=1` to keep it.

Unlike the Whizard example, KKMCee events are weighted. Each event has the nominal weight plus the CEEX variations
(`Weight`, `CEEX0`, `CEEX1`, `CEEX2`). `HepMCToEDMConverter` stores them in the `EventHeader` and their names in the
`EventWeightNames` metadata. KKMCee builds its electroweak tables at the start of every run, about 8 s, so a short
job is dominated by setup.

Modes: File and Fifo
--------------------

| | `Mode = "File"` (default) | `Mode = "Fifo"` |
| --- | --- | --- |
| When the generator runs | To completion in `initialize()`, before the first event | Alongside the event loop |
| Intermediate file | The full sample is on disk, removed in `finalize()` by default | None: `OutputFile` is a named pipe |
| First event available | After all events are generated | As soon as the generator writes it |
| Requirement on the generator | Writes a regular file | Writes the output once, in order, without seeking or reopening it |

Use File mode when you want behaviour identical to CMSSW, or to keep the generated file (`RemoveOutputFile = False`).
Use Fifo mode for large samples, or to overlap generation with simulation and reconstruction.

Parallel jobs
-------------

There are two ways to use several cores, and they can be combined:

- **Threads inside the generator:** `NumberOfThreads` is passed as `{nThreads}`. This only helps if the generator or
  its wrapper is multithreaded itself.
- **Several generator processes:** with `NumberOfJobs = N`, the tool starts N instances of the program in parallel and
  splits the events between them. This is CMSSW's `generateConcurrently` mode and works for any generator,
  including single-threaded ones such as Whizard.

```python
whizard.NumberOfJobs = 4      # 4 Whizard processes...
whizard.NumberOfThreads = 1   # ...each told to use 1 thread, as in CMSSW
```

```sh
k4run $K4GEN/examples/externalGenerator_whizard.py --externalMode Fifo --jobs 4
```

With N > 1 jobs:

| | Job *i* (counting from 0) |
| --- | --- |
| Events | `nEvents / N`; the first `nEvents % N` jobs get one more. With 10 events and 3 jobs: 4, 3, 3. |
| Seed | `Seed + i`, as in CMSSW. |
| Output file | `OutputFile` with `_job<i>` before the extension: `events.hepmc` → `events_job0.hepmc` |
| Log file | `LogFile` with the same suffix |
| Working directory | `<WorkingDirectory or current directory>/<tool name>_job<i>/`, created by the tool and removed in `finalize()` unless `KeepJobDirectories = True` |
| `{jobIndex}` | `i` |
| Event number | Renumbered 0, 1, 2, … in the order the events are read (`RenumberEvents`, default on), since every job starts its own numbering |

Separate working directories mean that scripts which write fixed file names (`events.lhe`, grids, process libraries)
do not overwrite each other. `{nEvents}`, `{seed}` and `{outputFile}` are the values for the job.

**Event order.** The jobs are read in turn: one event from job 0, one from job 1, …, then job 0 again. A job that has
delivered its share is skipped. The order is the same in File and Fifo mode and is reproducible for a given `Seed` and
`NumberOfJobs`. In Fifo mode it also keeps every job running: a job never waits on a full pipe while the tool reads
another job's events to the end. All jobs therefore have to deliver events at a similar rate; the slowest one sets
the pace.

**Failures.** If one job fails, the others are stopped and the Gaudi job fails. The message names the job, e.g.
`External generator k4gen-run-whizard (job 2) failed with exit code 1`.

If more jobs than events are requested, only as many jobs as events are started (with a warning).

Seeds `Seed, Seed+1, …` are fine for generators that derive their random state from the seed by a proper
initialisation. If you need the job seeds to be further apart, build them in the wrapper script from `{seed}` and
`{jobIndex}`.

Configuration
-------------

| Property | Default | Meaning |
| -------- | ------- | ------- |
| `Executable` | — | Program or script to run, looked up in `PATH`. Required. |
| `Arguments` | `[]` | Arguments, with placeholders (see below) |
| `OutputFile` | — | Path the generator writes and the tool reads. Required. |
| `Mode` | `"File"` | `"File"` or `"Fifo"` |
| `NumberOfEvents` | `-1` | Number of events to request; `-1` uses `EvtMax` of the `ApplicationMgr` |
| `Seed` | `42` | Random seed, also stored as `GeneratorRandomSeed` in the metadata |
| `NumberOfThreads` | `1` | Passed to every generator job as `{nThreads}` |
| `NumberOfJobs` | `1` | Number of generator processes to run in parallel, splitting the events ([Parallel jobs](#parallel-jobs)) |
| `WorkingDirectory` | `""` | Working directory of the generator (default: that of the Gaudi job); with N > 1 jobs, the parent of the job directories |
| `KeepJobDirectories` | `False` | Keep the per-job working directories created for N > 1 jobs |
| `RenumberEvents` | `True` | With N > 1 jobs: number the events 0, 1, 2, … in the order they are read. Not used with one job. |
| `LogFile` | `""` | Send the generator's stdout and stderr to this file (default: the job's output); `_job<i>` suffix for N > 1 jobs |
| `RemoveOutputFile` | `True` | Delete the output files in `finalize()` (named pipes are always deleted) |
| `FailOnLeftoverEvents` | `False` | Fail instead of warning if the generator wrote more events than the job used |
| `ExitTimeout` | `60` | Fifo mode: seconds to wait after the last event for the generator to exit before it is killed |
| `StoreResourceUsage` | `True` | Store each job's user and system CPU time in the metadata ([CPU time](#cpu-time-of-the-generators)) |
| `GeneratorName` | executable name | Name stored in the `GeneratorToolNames` metadata |
| `GeneratorVersion` | `""` | Version stored in the `GeneratorToolVersions` metadata |

### Placeholders in `Arguments`

Placeholders are replaced in every argument and can appear inside a longer string, for example
`"--events={nEvents}"`.

| Placeholder | Replaced by |
| ----------- | ----------- |
| `{nEvents}` | `NumberOfEvents`, or `EvtMax` |
| `{seed}` | `Seed` (`Seed + i` for job *i*) |
| `{nThreads}` | `NumberOfThreads` |
| `{outputFile}` | Absolute path of the output file (per job for N > 1 jobs) |
| `{jobIndex}` | Index of the job, `0` … `N-1` (always `0` with one job) |

`{nEvents}` is the number of events for this job when there is more than one. `{outputFile}` is always an absolute
path, because the generator may run in a different directory (`WorkingDirectory`, job directories). A relative
`OutputFile` is relative to the directory of the Gaudi job.

For comparison, CMSSW's `ExternalLHEProducer` always calls `script gridpack nEvents seed nThreads extra...`.
The same call here is `Arguments = ["gridpack.tar.xz", "{nEvents}", "{seed}", "{nThreads}", ...]`.

Writing a wrapper for another generator
---------------------------------------

Usually it is easiest to have the tool run a small shell script rather than the generator itself. The script needs to:

1. Take the event count, seed and output path as arguments.
2. Write exactly the requested number of events to the output path, in HepMC3 ascii, HepMC2 ascii or LHEF.
   In Fifo mode, the path already exists as a named pipe: open and write it, do not delete or rename it.
3. Return a non-zero exit code on failure. Use `set -e` in bash, or end with `exec generator ...`.
4. Keep scratch files (compiled process libraries, grids, ...) in its own work directory, since the job's
   directory is shared with other outputs. `k4gen-run-whizard` and `k4gen-run-kkmc` use `mktemp -d` and remove the
   directory on exit; set `K4GEN_KEEP_WHIZARD_WORKDIR=1` or `K4GEN_KEEP_KKMC_WORKDIR=1` to keep it for debugging.

To be usable with `NumberOfJobs > 1`, the script must also not write to shared fixed locations outside its working
directory. The tool gives each job its own working directory, so files written there are safe.

`k4Gen/tests/dummy_generator.sh` is a minimal working example: about 20 lines that write fixed HepMC3 events.
`scripts/k4gen-run-whizard` (template filling) and `scripts/k4gen-run-kkmc` (passing options through to an existing
generator script) are complete wrappers for two common patterns.

Error handling
--------------

| Situation | Result |
| --------- | ------ |
| Executable not found or not executable | `initialize()` fails: `Could not start <exe>: No such file or directory` |
| Generator exits with a non-zero code | Job fails: `External generator <exe> failed with exit code N` (in File mode in `initialize()`; in Fifo mode at the end of the stream, or right after the event loop if it fails after its last event, in which case the Gaudi job fails at the end) |
| Generator killed by a signal | Job fails: `... was terminated by signal N (...)` |
| Fewer events than requested | Job fails: `External generator produced fewer events (n) than were requested (N)` |
| The Gaudi job asks for more events than `NumberOfEvents` | Job fails: `All N requested events have been read: set NumberOfEvents to the number of events the job processes` |
| More events than requested | Warning, or an error with `FailOnLeftoverEvents = True` |
| Fifo mode, generator still writing when the job is done | The read end is closed. A generator that then dies of `SIGPIPE` is not an error. One still running after `ExitTimeout` gets `SIGTERM`, then `SIGKILL`. |
| Fifo mode, generator dies before opening the pipe | Detected while waiting for the pipe; `initialize()` fails with its exit status |
| One of several jobs fails | The other jobs are stopped and the Gaudi job fails; the message contains `(job i)` |

When `initialize()` fails, the tool stops all jobs it started and removes the output files and job directories.
Log files written with `LogFile` are kept. Set `KeepJobDirectories = True` to look at a failed job's working
directory.

CPU time of the generators
--------------------------

Gaudi's timing (`ChronoStatSvc`, the timing auditors, the job summary) only counts the CPU time of the Gaudi process
itself, not that of its child processes. In File mode the generation shows up as a long, nearly CPU-free
`initialize()` of the `GenAlg`. In Fifo mode it shows up as wall time of `GenAlg::execute`, spent waiting on the
pipe.

The tool therefore collects the CPU time of every job itself, with `wait4` when it reaps the process. This includes
the processes the job started and waited for, e.g. the generator behind a wrapper script. At the end of the event
loop it logs:

```
KKMCeeGen.KKMCee  INFO Job 0: user CPU 9.09 s, system CPU 0.50 s
...
KKMCeeGen.KKMCee  INFO External generator CPU time, not included in Gaudi's timing: user 27.2 s, system 1.6 s (sum over jobs)
```

With `StoreResourceUsage = True` (default), the per-job values in seconds are also stored in the metadata of the
output file as `<tool name>.UserCPUTime` and `<tool name>.SystemCPUTime` (e.g. `KKMCeeGen.KKMCee.UserCPUTime`), one
entry per job. This needs the tool to be the signal or pileup provider of a `GenAlg`; see
[Implementation notes](#implementation-notes).

Peak memory is not reported. On Linux, the maximum resident set size of a process started from Gaudi begins at the
memory high-water mark of the Gaudi process (a 4 kB shell script reports about 1 GB), so it says nothing about the
generator. If you need it, measure it inside the wrapper script, e.g. `/usr/bin/time -f %M generator ...`, since
processes started by the small wrapper are not affected.

Tests
-----

The tests are in `k4Gen/CMakeLists.txt` and run with `ctest -R "ExternalGen|Whizard|KKMC"`.

| Test | Checks |
| ---- | ------ |
| `ExternalGenDummy{File,Fifo}` + `...Check` | 10 events end up in EDM4hep with a μ+μ- pair, the generator metadata and the per-job CPU time metadata (`tests/check_external_output.py`; the Whizard and KKMCee checks verify the CPU metadata too) |
| `ExternalGenDummy{File,Fifo}ExitCode` | A generator exiting with code 3 fails the job with that code in the message |
| `ExternalGenDummy{File,Fifo}TooFewEvents` | A generator writing 5 of 10 events fails the job |
| `ExternalGenDummy{File,Fifo}Jobs3` + `...Check` | 10 events from 3 parallel jobs: job *i* ran with seed 42+*i* and the events arrive round robin (the dummy's event numbers are `seed*1000 + i`) |
| `ExternalGenDummy{File,Fifo}Jobs3ExitCode` | Jobs 1 and 2 of 3 fail (`--dummyExitCode {jobIndex}`): the Gaudi job fails and names the job |
| `WhizardExternal{File,Fifo}` + `...Check` | The full Whizard → EDM4hep chain. Only added if `whizard` is found at configure time. |
| `WhizardExternalFifoJobs3` + `...Check` | Three Whizard processes in parallel, streamed |
| `KKMCExternal{File,Fifo,FifoJobs3}` + `...Check` + `...WeightsCheck` | KKMCee → EDM4hep with one or three jobs: μ+μ- in every event, the 4 weights and their names (`tests/check_event_weights.py`), and event numbers 0–9 (renumbered with three jobs). Only added if `KKMCee` is found at configure time. |

The dummy tests do not need any generator installed. Each Whizard test takes about 10 s, most of it compiling the
process library; each KKMCee test about 17 s, most of it building the electroweak tables.

Implementation notes
--------------------

- **Process start:** `posix_spawnp` instead of CMSSW's `fork` + `execvp`. Nothing runs in the child of a possibly
  multithreaded Gaudi process before the exec, and a failed exec is returned directly as an error code, which
  removes the need for CMSSW's close-on-exec pipe. As in CMSSW, only stdin, stdout and stderr are inherited
  (`posix_spawn_file_actions_addclosefrom_np`). The environment is passed on unchanged.
- **Reading from a pipe:** `HepMC3::deduce_reader` cannot be used on a named pipe. It reads the first lines to detect
  the format and then rewinds or reopens the input, which loses data unless the writer happens to write everything
  in one go. A slow writer, such as one writing line by line, then fails with errors like
  `ReaderAscii: particle ID is out of expected range`. `PipeReaderHelper.h` therefore opens the pipe once, detects the
  format from the first lines itself, and gives the HepMC3 reader a stream that replays those bytes before reading on
  from the pipe. File mode still uses `deduce_reader`.
- **Opening the pipe** blocks until the generator opens it for writing. The tool opens it in a background task and
  meanwhile checks whether the generator has exited, so a generator that fails early cannot hang the job.
- **End of the run:** the tool's `stop()`, which Gaudi calls right after the event loop, checks for leftover events,
  waits for the jobs to exit, checks their status and logs their CPU time. Storing that as metadata cannot happen
  there, because k4FWCore refuses metadata while the job is still running. A tool's own `finalize()` is too late,
  because tools are finalized after the `Writer` has written the output file and its metadata. `IHepMCProviderTool`
  therefore has an optional `putMetadata()` (by default a no-op), which `GenAlg::finalize()` calls for its signal and
  pileup providers, inside that window. Other providers can use it for metadata that is only known at the end of
  the run.
- **Units:** events are converted to GeV and mm with the helper shared with `HepMCFileReader` (`HepMCUnitsHelper.h`).
- **Metadata:** if the generator's file carries no tool information, the tool adds `GeneratorName` and
  `GeneratorVersion` to the event's `GenRunInfo`. `HepMCToEDMConverter` stores these as metadata.

Limitations and possible extensions
-----------------------------------

- **Parallel jobs on one machine only.** `NumberOfJobs` runs the processes locally; with N jobs on M cores, N
  should not exceed M. Spreading a sample over batch jobs is still done with separate Gaudi jobs and different
  `Seed` values.
- **Round robin means the slowest job sets the pace** in Fifo mode. For generators with very uneven event times,
  File mode avoids the coupling, at the cost of waiting for all jobs to finish before the first event.
- **No post-generation command** like CMSSW's `postGenerationCommand`. Put such steps in the wrapper script.
- **Parton-level LHE output** (e.g. MadGraph) is read as HepMC with `ReaderLHEF`, with no parton shower. To shower,
  use `PythiaInterface` with an LHE input instead (`Beams:frameType = 4`).
- **Setup cost on every run.** Whizard compiles the process library and KKMCee builds its electroweak tables from
  scratch in a new work directory for every job, which takes seconds per run. For production, a wrapper could reuse
  a prepared work directory, integration grids or tables.
