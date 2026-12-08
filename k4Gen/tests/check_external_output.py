#!/usr/bin/env python3
"""Check the EDM4hep output of an ExternalGeneratorTool job producing e+e- -> mu+mu-:
the file has the expected number of events, every event has a final-state (generator
status 1) mu+ and mu-, and the metadata names the generator.

Usage: check_external_output.py <edm4hep_file> <n_events> <generator_name>
                                [--jobs N --seed S] [--cpu-metadata TOOL [--jobs N]]

--jobs/--seed (for tests/dummy_generator.sh, whose event numbers are seed * 1000 + i): also check
that job j ran with seed + j and that the events were read from the jobs in turn.
--cpu-metadata TOOL: also check that the metadata has TOOL.UserCPUTime and TOOL.SystemCPUTime,
one non-negative value per job (TOOL is the full Gaudi name of the ExternalGeneratorTool).
"""

import argparse
import sys

from podio import reading


def fail(msg):
    print(f"check_external_output: FAILURE: {msg}")
    sys.exit(1)


def as_list(value):
    # podio returns a single value for a vector parameter with one entry, strings possibly as bytes
    values = [value] if isinstance(value, (str, bytes)) else list(value)
    return [v.decode() if isinstance(v, bytes) else v for v in values]


def expected_event_numbers(n_events, n_jobs, seed):
    """Event numbers in the order ExternalGeneratorTool reads them: round robin over the jobs"""
    counts = [n_events // n_jobs + (1 if j < n_events % n_jobs else 0) for j in range(n_jobs)]
    read = [0] * n_jobs
    numbers = []
    job = 0
    while len(numbers) < n_events:
        if read[job] < counts[job]:
            numbers.append((seed + job) * 1000 + read[job])
            read[job] += 1
        job = (job + 1) % n_jobs
    return numbers


parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("file")
parser.add_argument("n_events", type=int)
parser.add_argument("generator")
parser.add_argument("--jobs", type=int, default=1, help="Number of generator jobs")
parser.add_argument("--seed", type=int, default=None, help="Base seed: check the dummy's event numbers")
parser.add_argument("--cpu-metadata", default=None, metavar="TOOL", help="Check the CPU time metadata of TOOL")
args = parser.parse_args()

file_name, expected_events, generator = args.file, args.n_events, args.generator
expected_numbers = None
if args.seed is not None:
    expected_numbers = expected_event_numbers(expected_events, args.jobs, args.seed)
reader = reading.get_reader(file_name)

n_events = 0
event_numbers = []
for frame in reader.get("events"):
    particles = frame.get("MCParticles")
    final_pdgs = [p.getPDG() for p in particles if p.getGeneratorStatus() == 1]
    if 13 not in final_pdgs or -13 not in final_pdgs:
        fail(f"event {n_events}: no final-state mu+ mu- pair, final-state PDG ids {final_pdgs}")
    headers = frame.get("EventHeader")
    if len(headers) != 1:
        fail(f"event {n_events}: no EventHeader")
    event_numbers.append(headers[0].getEventNumber())
    n_events += 1

if n_events != expected_events:
    fail(f"{n_events} events in the file, expected {expected_events}")

if expected_numbers is not None and event_numbers != expected_numbers:
    fail(f"event numbers {event_numbers}, expected {expected_numbers}")

metadata = reader.get("metadata")[0]
tools = as_list(metadata.get_parameter("GeneratorToolNames"))
if generator not in tools:
    fail(f"GeneratorToolNames {tools} does not contain {generator}")

cpu_summary = ""
if args.cpu_metadata:
    for kind in ("UserCPUTime", "SystemCPUTime"):
        name = f"{args.cpu_metadata}.{kind}"
        if name not in metadata.parameters:
            fail(f"metadata parameter {name} is missing")
        value = metadata.get_parameter(name)
        # podio returns a single value for a vector parameter with one entry
        values = [value] if isinstance(value, (int, float)) else list(value)
        if len(values) != args.jobs or any(v < 0 for v in values):
            fail(f"{name} = {values}, expected {args.jobs} non-negative values")
        cpu_summary += f", {kind} {[round(v, 2) for v in values]}"

print(f"check_external_output: OK: {n_events} events with a mu+ mu- pair, tools {tools}{cpu_summary}")
