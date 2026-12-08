#!/usr/bin/env python3
"""Check the EDM4hep output of an ExternalGeneratorTool job producing e+e- -> mu+mu-:
the file has the expected number of events, every event has a final-state (generator
status 1) mu+ and mu-, and the metadata names the generator.

Usage: check_external_output.py <edm4hep_file> <n_events> <generator_name> [<n_jobs> <seed>]

With <n_jobs> and <seed> (for tests/dummy_generator.sh, whose event numbers are seed * 1000 + i)
it also checks that job j ran with seed + j and that the events were read from the jobs in turn.
"""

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


file_name, expected_events, generator = sys.argv[1], int(sys.argv[2]), sys.argv[3]
expected_numbers = None
if len(sys.argv) > 5:
    expected_numbers = expected_event_numbers(expected_events, int(sys.argv[4]), int(sys.argv[5]))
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

print(f"check_external_output: OK: {n_events} events with a mu+ mu- pair, tools {tools}")
