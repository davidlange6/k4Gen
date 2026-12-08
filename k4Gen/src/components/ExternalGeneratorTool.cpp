#include "ExternalGeneratorTool.h"
#include "HepMCUnitsHelper.h"
#include "PipeReaderHelper.h"

#include "Gaudi/Property.h"
#include "GaudiKernel/IProperty.h"
#include "GaudiKernel/ISvcLocator.h"
#include "HepMC3/GenEvent.h"
#include "HepMC3/GenRunInfo.h"
#include "HepMC3/Reader.h"
#include "HepMC3/ReaderFactory.h"

#include "edm4hep/Constants.h"
#include "k4FWCore/MetadataUtils.h"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#include <numeric>
#include <thread>

extern char** environ;

DECLARE_COMPONENT(ExternalGeneratorTool)

namespace fs = std::filesystem;

namespace {
void replaceAll(std::string& str, const std::string& from, const std::string& to) {
  for (auto pos = str.find(from); pos != std::string::npos; pos = str.find(from, pos + to.size())) {
    str.replace(pos, from.size(), to);
  }
}

/// dir/name.ext -> dir/name_job<i>.ext
std::string withJobSuffix(const std::string& path, int index) {
  fs::path p(path);
  return (p.parent_path() / (p.stem().string() + "_job" + std::to_string(index) + p.extension().string())).string();
}

constexpr auto pollInterval = std::chrono::milliseconds(100);
} // namespace

ExternalGeneratorTool::ExternalGeneratorTool(const std::string& type, const std::string& name, const IInterface* parent)
    : AlgTool(type, name, parent) {
  declareInterface<IHepMCProviderTool>(this);
}

ExternalGeneratorTool::~ExternalGeneratorTool() {
  // Only reached with running children if initialize or finalize failed half-way
  for (auto& job : m_jobs) {
    job.reader.reset();
  }
  killAllJobs();
}

std::string ExternalGeneratorTool::jobLabel(const Job& job) const {
  return m_jobs.size() > 1 ? " (job " + std::to_string(job.index) + ")" : "";
}

StatusCode ExternalGeneratorTool::setupJobs() {
  const int nJobs = std::min(m_numberOfJobs.value(), m_nEvents);
  if (nJobs < 1) {
    error() << "NumberOfJobs has to be at least 1" << endmsg;
    return StatusCode::FAILURE;
  }
  if (nJobs < m_numberOfJobs.value()) {
    warning() << "Only " << m_nEvents << " events requested: running " << nJobs << " instead of "
              << m_numberOfJobs.value() << " jobs" << endmsg;
  }

  // Relative paths are relative to the working directory of the Gaudi job, not that of the
  // program, which may run elsewhere
  const fs::path baseDir = m_workingDirectory.empty() ? fs::current_path() : fs::absolute(m_workingDirectory.value());

  m_jobs.clear();
  m_jobs.resize(nJobs);
  for (int i = 0; i < nJobs; ++i) {
    auto& job = m_jobs[i];
    job.index = i;
    // As evenly as possible, the first jobs get one more if it does not divide
    job.nEvents = m_nEvents / nJobs + (i < m_nEvents % nJobs ? 1 : 0);
    job.seed = m_seed.value() + i;
    if (nJobs == 1) {
      job.outputFile = fs::absolute(m_outputFile.value()).string();
      job.logFile = m_logFile.empty() ? "" : fs::absolute(m_logFile.value()).string();
      job.workDir = m_workingDirectory.empty() ? "" : baseDir.string();
    } else {
      // Separate directories, like ExternalLHEProducer with generateConcurrently: scripts that
      // write fixed file names in their working directory do not overwrite each other
      job.outputFile = fs::absolute(withJobSuffix(m_outputFile.value(), i)).string();
      job.logFile = m_logFile.empty() ? "" : fs::absolute(withJobSuffix(m_logFile.value(), i)).string();
      const fs::path dir = baseDir / (name() + "_job" + std::to_string(i));
      std::error_code ec;
      job.createdWorkDir = fs::create_directories(dir, ec);
      if (ec) {
        error() << "Could not create the job directory " << dir.string() << ": " << ec.message() << endmsg;
        return StatusCode::FAILURE;
      }
      job.workDir = dir.string();
    }
  }
  return StatusCode::SUCCESS;
}

std::vector<std::string> ExternalGeneratorTool::makeArgs(const Job& job) const {
  std::vector<std::string> args{m_executable.value()};
  for (auto arg : m_arguments.value()) {
    replaceAll(arg, "{nEvents}", std::to_string(job.nEvents));
    replaceAll(arg, "{seed}", std::to_string(job.seed));
    replaceAll(arg, "{nThreads}", std::to_string(m_numberOfThreads.value()));
    replaceAll(arg, "{outputFile}", job.outputFile);
    replaceAll(arg, "{jobIndex}", std::to_string(job.index));
    args.push_back(std::move(arg));
  }
  return args;
}

StatusCode ExternalGeneratorTool::initialize() {
  if (StatusCode sc = AlgTool::initialize(); sc.isFailure()) {
    return sc;
  }
  if (m_executable.empty() || m_outputFile.empty()) {
    error() << "Both Executable and OutputFile have to be set" << endmsg;
    return StatusCode::FAILURE;
  }
  if (m_modeName.value() == "File") {
    m_mode = Mode::File;
  } else if (m_modeName.value() == "Fifo") {
    m_mode = Mode::Fifo;
  } else {
    error() << "Unknown Mode '" << m_modeName.value() << "', use File or Fifo" << endmsg;
    return StatusCode::FAILURE;
  }

  m_nEvents = m_numberOfEvents.value();
  if (m_nEvents < 0) {
    // The ApplicationMgr is the service locator
    Gaudi::Property<int> evtMax{"EvtMax", -1};
    auto appMgr = serviceLocator().as<IProperty>();
    if (appMgr) {
      appMgr->getProperty(&evtMax).ignore();
    }
    m_nEvents = evtMax.value();
  }
  if (m_nEvents <= 0) {
    error() << "Number of events to generate is " << m_nEvents
            << ": set NumberOfEvents or a positive EvtMax in the ApplicationMgr" << endmsg;
    return StatusCode::FAILURE;
  }

  // On any failure stop what was started and remove the outputs and job directories. The
  // generator logs (LogFile) are kept; set KeepJobDirectories to keep the job directories too.
  if (StatusCode sc = setupJobs().andThen([this] { return startJobs(); }); sc.isFailure()) {
    for (auto& job : m_jobs) {
      job.reader.reset();
    }
    killAllJobs();
    cleanUp();
    return sc;
  }

  std::string generatorName = m_generatorName.value();
  if (generatorName.empty()) {
    generatorName = fs::path(m_executable.value()).filename().string();
  }
  m_runInfo = std::make_shared<HepMC3::GenRunInfo>();
  m_runInfo->tools().push_back({generatorName, m_generatorVersion.value(), "run by ExternalGeneratorTool"});
  k4FWCore::putParameter(edm4hep::labels::GeneratorRandomSeed, static_cast<int>(m_seed.value()), this);

  return StatusCode::SUCCESS;
}

StatusCode ExternalGeneratorTool::startJobs() {
  for (auto& job : m_jobs) {
    // A file left over from an earlier run must not be mistaken for the new output
    std::error_code ec;
    fs::remove(job.outputFile, ec);
    if (m_mode == Mode::Fifo && mkfifo(job.outputFile.c_str(), 0600) != 0) {
      error() << "Could not create the named pipe " << job.outputFile << ": " << std::strerror(errno) << endmsg;
      return StatusCode::FAILURE;
    }
  }

  info() << "Starting " << m_jobs.size() << " external generator job" << (m_jobs.size() > 1 ? "s" : "") << " for "
         << m_nEvents << " events (" << m_modeName.value() << " mode)" << endmsg;
  for (auto& job : m_jobs) {
    if (StatusCode sc = launchJob(job); sc.isFailure()) {
      return sc;
    }
  }

  if (m_mode == Mode::File) {
    if (StatusCode sc = waitForJobs(); sc.isFailure()) {
      return sc;
    }
    for (auto& job : m_jobs) {
      if (!fs::exists(job.outputFile)) {
        error() << "External generator" << jobLabel(job) << " finished but did not write " << job.outputFile << endmsg;
        return StatusCode::FAILURE;
      }
      job.reader = HepMC3::deduce_reader(job.outputFile);
      if (!job.reader || job.reader->failed()) {
        error() << "Could not deduce a reader for " << job.outputFile << endmsg;
        return StatusCode::FAILURE;
      }
    }
    return StatusCode::SUCCESS;
  }
  return openFifoReaders();
}

StatusCode ExternalGeneratorTool::launchJob(Job& job) {
  const auto args = makeArgs(job);
  std::vector<char*> argv;
  for (const auto& arg : args) {
    argv.push_back(const_cast<char*>(arg.c_str()));
  }
  argv.push_back(nullptr);

  {
    auto msg = info();
    msg << "Job " << job.index << ": " << job.nEvents << " events, seed " << job.seed << ":";
    for (const auto& arg : args) {
      msg << " " << arg;
    }
    if (!job.workDir.empty()) {
      msg << " (in " << job.workDir << ")";
    }
    msg << endmsg;
  }

  // posix_spawn instead of fork + exec: nothing runs in the child of this (possibly
  // multithreaded) process before the exec, and exec failures come back as return value
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  // Only stdin, stdout and stderr are inherited, like closeDescriptors in ExternalLHEProducer
  posix_spawn_file_actions_addclosefrom_np(&actions, 3);
  if (!job.logFile.empty()) {
    posix_spawn_file_actions_addopen(&actions, 1, job.logFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
  }
  if (!job.workDir.empty()) {
    posix_spawn_file_actions_addchdir_np(&actions, job.workDir.c_str());
  }

  const int rc = posix_spawnp(&job.pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    job.pid = -1;
    error() << "Could not start " << m_executable.value() << jobLabel(job) << ": " << std::strerror(rc) << endmsg;
    return StatusCode::FAILURE;
  }
  debug() << "Job " << job.index << " running with pid " << job.pid << endmsg;
  return StatusCode::SUCCESS;
}

bool ExternalGeneratorTool::pollJob(Job& job, bool block) {
  if (job.exited || job.pid <= 0) {
    return true;
  }
  int status = 0;
  struct rusage usage{};
  pid_t rc;
  do {
    // wait4 instead of waitpid: also returns the resources the job used, including those of the
    // processes it started and waited for (e.g. the generator behind a wrapper script)
    rc = wait4(job.pid, &status, block ? 0 : WNOHANG, &usage);
  } while (rc == -1 && errno == EINTR);
  if (rc == 0) {
    return false; // still running
  }
  if (rc == -1) {
    // Should not happen; treat it as a failure of the child
    error() << "waitpid failed for pid " << job.pid << ": " << std::strerror(errno) << endmsg;
    status = W_EXITCODE(255, 0);
  }
  job.pid = -1;
  job.exited = true;
  job.status = status;
  if (rc != -1) {
    job.usage = usage;
  }
  return true;
}

std::string ExternalGeneratorTool::statusProblem(int status) {
  if (WIFSIGNALED(status)) {
    return "was terminated by signal " + std::to_string(WTERMSIG(status)) + " (" + strsignal(WTERMSIG(status)) + ")";
  }
  if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
    return "failed with exit code " + std::to_string(WEXITSTATUS(status));
  }
  return "";
}

StatusCode ExternalGeneratorTool::waitForJobs() {
  // Poll rather than block on one job, so that a failing job stops the others at once
  while (true) {
    bool allDone = true;
    for (auto& job : m_jobs) {
      if (!pollJob(job, false)) {
        allDone = false;
        continue;
      }
      if (auto problem = statusProblem(job.status); !problem.empty()) {
        error() << "External generator " << m_executable.value() << jobLabel(job) << " " << problem << endmsg;
        killAllJobs();
        return StatusCode::FAILURE;
      }
    }
    if (allDone) {
      return StatusCode::SUCCESS;
    }
    std::this_thread::sleep_for(pollInterval);
  }
}

StatusCode ExternalGeneratorTool::openFifoReaders() {
  // Opening a named pipe for reading blocks until the writer opens it. If a job dies before
  // that, open its pipe once for writing ourselves to release the reader.
  // Not HepMC3::deduce_reader: its format detection loses data on a pipe (see openPipeReader).
  std::vector<std::future<std::shared_ptr<HepMC3::Reader>>> opened;
  for (const auto& job : m_jobs) {
    opened.push_back(std::async(std::launch::async, [path = job.outputFile]() -> std::shared_ptr<HepMC3::Reader> {
      try {
        return k4Gen::openPipeReader(path);
      } catch (...) {
        return nullptr;
      }
    }));
  }

  std::vector<bool> released(m_jobs.size(), false);
  bool failed = false;
  while (true) {
    bool allReady = true;
    for (std::size_t i = 0; i < m_jobs.size(); ++i) {
      if (opened[i].wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        continue;
      }
      allReady = false;
      auto& job = m_jobs[i];
      if (!released[i] && pollJob(job, false)) {
        // The job may also have written everything and exited normally in the meantime.
        // Jobs killed below after a failure are not reported again.
        if (auto problem = statusProblem(job.status); !problem.empty() && !failed) {
          error() << "External generator " << m_executable.value() << jobLabel(job) << " " << problem << endmsg;
          failed = true;
        }
        if (int fd = open(job.outputFile.c_str(), O_WRONLY | O_NONBLOCK); fd >= 0) {
          close(fd);
        }
        released[i] = true;
      }
    }
    if (allReady) {
      break;
    }
    if (failed) {
      // Release the readers still waiting for the other jobs, then give up
      killAllJobs();
      for (const auto& job : m_jobs) {
        if (int fd = open(job.outputFile.c_str(), O_WRONLY | O_NONBLOCK); fd >= 0) {
          close(fd);
        }
      }
    }
    std::this_thread::sleep_for(pollInterval);
  }

  for (std::size_t i = 0; i < m_jobs.size(); ++i) {
    m_jobs[i].reader = opened[i].get();
    if (!failed && (!m_jobs[i].reader || m_jobs[i].reader->failed())) {
      error() << "Could not deduce a reader for the events in the pipe " << m_jobs[i].outputFile << endmsg;
      failed = true;
    }
  }
  if (failed) {
    for (auto& job : m_jobs) {
      job.reader.reset();
    }
    killAllJobs();
    return StatusCode::FAILURE;
  }
  return StatusCode::SUCCESS;
}

StatusCode ExternalGeneratorTool::getNextEvent(HepMC3::GenEvent& event) {
  // Round robin over the jobs that still owe events: the same order in File and Fifo mode, and
  // in Fifo mode no job stalls on a full pipe while another one is being read
  Job* job = nullptr;
  for (std::size_t tries = 0; tries < m_jobs.size() && !job; ++tries) {
    auto& candidate = m_jobs[m_nextJob];
    m_nextJob = (m_nextJob + 1) % m_jobs.size();
    if (candidate.nRead < candidate.nEvents) {
      job = &candidate;
    }
  }
  if (!job) {
    error() << "All " << m_nEvents << " requested events have been read: set NumberOfEvents to the number of events "
            << "the job processes" << endmsg;
    return StatusCode::FAILURE;
  }

  if (!job->reader || !job->reader->read_event(event) || job->reader->failed()) {
    if (m_mode == Mode::Fifo) {
      // End of the stream: if the job failed, that is the more useful message
      pollJob(*job, true);
      if (auto problem = statusProblem(job->status); !problem.empty()) {
        error() << "External generator " << m_executable.value() << jobLabel(*job) << " " << problem << " after "
                << job->nRead << " events" << endmsg;
        return StatusCode::FAILURE;
      }
    }
    error() << "External generator" << jobLabel(*job) << " produced fewer events (" << job->nRead
            << ") than were requested (" << job->nEvents << ")" << endmsg;
    return StatusCode::FAILURE;
  }
  ++job->nRead;
  if (m_jobs.size() > 1 && m_renumberEvents) {
    event.set_event_number(m_nReadTotal);
  }
  ++m_nReadTotal;

  k4Gen::normaliseUnits(event);

  // Keep the run information of the file (e.g. weight names), but make sure the generator is named
  if (auto fileRunInfo = event.run_info(); fileRunInfo && m_runInfo) {
    if (fileRunInfo->tools().empty()) {
      fileRunInfo->tools() = m_runInfo->tools();
    }
  } else {
    event.set_run_info(m_runInfo);
  }
  return StatusCode::SUCCESS;
}

void ExternalGeneratorTool::killJob(Job& job) {
  if (job.pid <= 0) {
    return;
  }
  kill(job.pid, SIGTERM);
  for (int i = 0; i < 50 && !pollJob(job, false); ++i) {
    std::this_thread::sleep_for(pollInterval);
  }
  if (job.pid > 0) {
    kill(job.pid, SIGKILL);
    pollJob(job, true);
  }
}

void ExternalGeneratorTool::killAllJobs() {
  for (auto& job : m_jobs) {
    if (job.pid > 0) {
      kill(job.pid, SIGTERM);
    }
  }
  for (auto& job : m_jobs) {
    killJob(job);
  }
}

void ExternalGeneratorTool::cleanUp() {
  for (const auto& job : m_jobs) {
    std::error_code ec;
    if (m_removeOutputFile || m_mode == Mode::Fifo) {
      fs::remove(job.outputFile, ec);
    }
    if (job.createdWorkDir && !m_keepJobDirectories) {
      fs::remove_all(job.workDir, ec);
    }
  }
}

void ExternalGeneratorTool::reportResourceUsage() {
  // Only CPU time: ru_maxrss of a process started from Gaudi starts from the memory high-water
  // mark of the Gaudi process itself, so it says nothing about the generator
  const auto seconds = [](const timeval& tv) { return tv.tv_sec + tv.tv_usec * 1e-6; };
  std::vector<double> userTimes, systemTimes;
  for (const auto& job : m_jobs) {
    if (!job.exited) {
      continue;
    }
    userTimes.push_back(seconds(job.usage.ru_utime));
    systemTimes.push_back(seconds(job.usage.ru_stime));
    if (m_jobs.size() > 1) {
      info() << "Job " << job.index << ": user CPU " << userTimes.back() << " s, system CPU " << systemTimes.back()
             << " s" << endmsg;
    }
  }
  if (userTimes.empty()) {
    return;
  }
  const double totalUser = std::accumulate(userTimes.begin(), userTimes.end(), 0.);
  const double totalSystem = std::accumulate(systemTimes.begin(), systemTimes.end(), 0.);
  info() << "External generator CPU time, not included in Gaudi's timing: user " << totalUser << " s, system "
         << totalSystem << " s" << (m_jobs.size() > 1 ? " (sum over jobs)" : "") << endmsg;
}

void ExternalGeneratorTool::finishJobs() {
  if (m_jobsFinished) {
    return;
  }
  m_jobsFinished = true;

  for (auto& job : m_jobs) {
    // Like ExternalLHEProducer::endRun: events the job did not use point to a misconfiguration
    if (job.reader && job.nRead >= job.nEvents) {
      HepMC3::GenEvent extra;
      if (job.reader->read_event(extra) && !job.reader->failed()) {
        auto& msg = m_failOnLeftoverEvents ? error() : warning();
        msg << "External generator" << jobLabel(job) << " produced more events than the " << job.nRead
            << " that were used" << endmsg;
        if (m_failOnLeftoverEvents) {
          m_finishResult = StatusCode::FAILURE;
        }
      }
    }
    // Closes the read end of the pipe: a job still writing gets SIGPIPE
    job.reader.reset();
  }

  // In File mode all jobs have been reaped in initialize
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(m_exitTimeout.value());
  for (auto& job : m_jobs) {
    while (!pollJob(job, false) && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(pollInterval);
    }
    if (!job.exited) {
      warning() << "External generator" << jobLabel(job) << " still running " << m_exitTimeout.value()
                << " s after the last event, killing it" << endmsg;
      killJob(job);
      continue;
    }
    if (auto problem = statusProblem(job.status); !problem.empty()) {
      const bool brokenPipe = WIFSIGNALED(job.status) && WTERMSIG(job.status) == SIGPIPE;
      if (brokenPipe && job.nRead >= job.nEvents) {
        // We stopped reading before it stopped writing
        info() << "External generator" << jobLabel(job) << " " << problem << " after all requested events were read"
               << endmsg;
      } else {
        error() << "External generator " << m_executable.value() << jobLabel(job) << " " << problem << endmsg;
        m_finishResult = StatusCode::FAILURE;
      }
    }
  }

  reportResourceUsage();
  info() << "Read " << m_nReadTotal << " events from " << m_jobs.size() << " external generator job"
         << (m_jobs.size() > 1 ? "s" : "") << endmsg;
}

StatusCode ExternalGeneratorTool::putMetadata() {
  finishJobs(); // normally done in stop() already
  if (!m_storeResourceUsage) {
    return StatusCode::SUCCESS;
  }
  const auto seconds = [](const timeval& tv) { return tv.tv_sec + tv.tv_usec * 1e-6; };
  std::vector<double> userTimes, systemTimes;
  for (const auto& job : m_jobs) {
    if (job.exited) {
      userTimes.push_back(seconds(job.usage.ru_utime));
      systemTimes.push_back(seconds(job.usage.ru_stime));
    }
  }
  if (!userTimes.empty()) {
    k4FWCore::putParameter(name() + ".UserCPUTime", userTimes, this);
    k4FWCore::putParameter(name() + ".SystemCPUTime", systemTimes, this);
  }
  return StatusCode::SUCCESS;
}

StatusCode ExternalGeneratorTool::stop() {
  // Right after the event loop: wait for the generators while the job is still running, so that
  // their status and CPU time are known before anything is finalized
  finishJobs();
  return AlgTool::stop();
}

StatusCode ExternalGeneratorTool::finalize() {
  // Normally done in stop() already
  finishJobs();
  cleanUp();
  if (StatusCode sc = AlgTool::finalize(); sc.isFailure()) {
    return sc;
  }
  return m_finishResult;
}
