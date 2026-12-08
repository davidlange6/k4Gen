#ifndef GENERATION_EXTERNALGENERATORTOOL_H
#define GENERATION_EXTERNALGENERATORTOOL_H

#include "GaudiKernel/AlgTool.h"
#include "Generation/IHepMCProviderTool.h"

#include <sys/resource.h>
#include <sys/types.h>

#include <memory>
#include <string>
#include <vector>

namespace HepMC3 {
class GenEvent;
class GenRunInfo;
class Reader;
} // namespace HepMC3

/** Runs an external generator program and provides the events it writes as HepMC.
 *
 *  Modelled on ExternalLHEProducer in CMSSW. The program is started with posix_spawnp in
 *  initialize(), with the arguments from the Arguments property after substituting the
 *  placeholders {nEvents}, {seed}, {nThreads}, {outputFile} and {jobIndex}. It must write the
 *  events to {outputFile} in a format HepMC3 recognises (HepMC3/HepMC2 ascii, LHEF).
 *
 *  Mode "File" (default): wait until the program has finished, then read its output.
 *  Mode "Fifo":           create the output as a named pipe and read the events while the
 *                         program writes them; no intermediate file is kept on disk.
 *
 *  With NumberOfJobs = N > 1 the events are split over N instances of the program, job i with
 *  seed Seed + i, its own output file (OutputFile with a _job<i> suffix) and its own working
 *  directory. The events are read from the jobs in turn (round robin) and, unless
 *  RenumberEvents is false, renumbered 0, 1, 2, ... since the jobs' event numbers overlap.
 *
 *  A non-zero exit code or a signal of the program is an error, as are too few events.
 *
 *  The CPU time of the jobs is not part of Gaudi's own timing: it is logged after the event loop
 *  (stop()) and, with StoreResourceUsage, stored as metadata through putMetadata(), which
 *  GenAlg::finalize() calls before the output is written.
 */
class ExternalGeneratorTool : public AlgTool, virtual public IHepMCProviderTool {
public:
  ExternalGeneratorTool(const std::string& type, const std::string& name, const IInterface* parent);
  ~ExternalGeneratorTool() override;

  StatusCode initialize() override;
  StatusCode stop() override;
  StatusCode finalize() override;

  StatusCode getNextEvent(HepMC3::GenEvent& event) override;
  /// Store the CPU time of the jobs as metadata (StoreResourceUsage)
  StatusCode putMetadata() override;

private:
  enum class Mode { File, Fifo };

  /// One instance of the external program
  struct Job {
    int index{0};
    int nEvents{0};
    unsigned int seed{0};
    std::string outputFile;     ///< absolute path
    std::string logFile;        ///< absolute path, empty to inherit stdout/stderr
    std::string workDir;        ///< empty to inherit the working directory of the Gaudi job
    bool createdWorkDir{false}; ///< the tool created workDir and removes it in finalize
    pid_t pid{-1};              ///< -1 when not started or already reaped
    bool exited{false};         ///< the process has been reaped, its waitpid status is in status
    int status{0};
    struct rusage usage{}; ///< CPU time of the process and the descendants it waited for, from wait4
    int nRead{0};
    std::shared_ptr<HepMC3::Reader> reader;
  };

  /// Fill m_jobs: split the events, choose seeds, file names and working directories
  StatusCode setupJobs();
  /// Create the outputs, start the jobs and open the readers
  StatusCode startJobs();
  /// The arguments for a job with the placeholders replaced, Executable first
  std::vector<std::string> makeArgs(const Job& job) const;
  /// Start a job
  StatusCode launchJob(Job& job);
  /// waitpid on a job; returns true if it has exited (now or earlier)
  bool pollJob(Job& job, bool block);
  /// Human readable description of a waitpid status, empty if the child exited with code 0
  static std::string statusProblem(int status);
  /// " (job i)" if there is more than one job, for messages
  std::string jobLabel(const Job& job) const;
  /// File mode: wait for all jobs, stop the others as soon as one fails
  StatusCode waitForJobs();
  /// Fifo mode: open the readers on the named pipes without blocking forever if a job dies first
  StatusCode openFifoReaders();
  /// Terminate and reap a job that is still running
  void killJob(Job& job);
  void killAllJobs();
  /// Remove the output files or pipes if requested, and the job directories the tool created
  void cleanUp();
  /// After the event loop: check for leftover events, wait for the jobs to exit and check their
  /// status, report their CPU time. Called from stop() or, if the job never got there, from
  /// finalize(). Failures end up in m_finishResult.
  void finishJobs();
  /// Log the CPU time used by the jobs (not part of Gaudi's own timing)
  void reportResourceUsage();

  Gaudi::Property<std::string> m_executable{this, "Executable", "", "Program or script to run (searched in PATH)"};
  Gaudi::Property<std::vector<std::string>> m_arguments{
      this, "Arguments", {}, "Arguments; {nEvents}, {seed}, {nThreads}, {outputFile} and {jobIndex} are substituted"};
  Gaudi::Property<std::string> m_outputFile{
      this, "OutputFile", "", "File the program writes the events to (with a _job<i> suffix if NumberOfJobs > 1)"};
  Gaudi::Property<std::string> m_modeName{this, "Mode", "File",
                                          "File: run to completion, then read; Fifo: stream through a named pipe"};
  Gaudi::Property<int> m_numberOfEvents{this, "NumberOfEvents", -1,
                                        "Number of events to request; -1 takes EvtMax of the ApplicationMgr"};
  Gaudi::Property<unsigned int> m_seed{this, "Seed", 42, "Random seed passed as {seed}; job i gets Seed + i"};
  Gaudi::Property<int> m_numberOfThreads{this, "NumberOfThreads", 1,
                                         "Number of threads passed as {nThreads} to every job"};
  Gaudi::Property<int> m_numberOfJobs{this, "NumberOfJobs", 1,
                                      "Number of instances of the program to run in parallel, splitting the events"};
  Gaudi::Property<bool> m_renumberEvents{
      this, "RenumberEvents", true,
      "With NumberOfJobs > 1: number the events 0, 1, 2, ... in the order they are read, since the event numbers "
      "of the jobs overlap. Not used with one job"};
  Gaudi::Property<std::string> m_workingDirectory{
      this, "WorkingDirectory", "",
      "Working directory of the program (default: current); with NumberOfJobs > 1 each job gets a subdirectory"};
  Gaudi::Property<bool> m_keepJobDirectories{this, "KeepJobDirectories", false,
                                             "Keep the per-job working directories created for NumberOfJobs > 1"};
  Gaudi::Property<std::string> m_logFile{
      this, "LogFile", "",
      "Redirect stdout and stderr of the program to this file (with a _job<i> suffix if NumberOfJobs > 1)"};
  Gaudi::Property<bool> m_removeOutputFile{this, "RemoveOutputFile", true, "Delete the output files in finalize"};
  Gaudi::Property<bool> m_failOnLeftoverEvents{this, "FailOnLeftoverEvents", false,
                                               "Fail the job if the program wrote more events than were used"};
  Gaudi::Property<int> m_exitTimeout{
      this, "ExitTimeout", 60,
      "Fifo mode: seconds to wait after the event loop for the programs to exit before killing them"};
  Gaudi::Property<bool> m_storeResourceUsage{
      this, "StoreResourceUsage", true,
      "Store the user and system CPU time [s] of each job in the metadata, as <tool name>.UserCPUTime and "
      "<tool name>.SystemCPUTime (needs the tool to be the provider of a GenAlg)"};
  Gaudi::Property<std::string> m_generatorName{
      this, "GeneratorName", "", "Generator name for the run info metadata (default: the executable name)"};
  Gaudi::Property<std::string> m_generatorVersion{this, "GeneratorVersion", "",
                                                  "Generator version for the run info metadata"};

  Mode m_mode{Mode::File};
  int m_nEvents{0};
  std::vector<Job> m_jobs;
  std::size_t m_nextJob{0};
  int m_nReadTotal{0};
  bool m_jobsFinished{false};
  StatusCode m_finishResult{StatusCode::SUCCESS};
  std::shared_ptr<HepMC3::GenRunInfo> m_runInfo;
};

#endif // GENERATION_EXTERNALGENERATORTOOL_H
