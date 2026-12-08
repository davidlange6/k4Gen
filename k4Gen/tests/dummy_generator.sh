#!/bin/bash
# Stand-in for an external generator, for testing ExternalGeneratorTool without Whizard.
# Writes <nEvents> HepMC3 ascii events e+e- -> mu+mu- to <outputFile> (which may be a named
# pipe), then exits with <exitCode> (default 0). The event numbers are seed * 1000 + i, so
# tests can tell which job (seed) an event came from.
#
# Usage: dummy_generator.sh <nEvents> <seed> <outputFile> [exitCode]
set -eu
nevents=$1
seed=$2
output=$3
exitcode=${4:-0}

echo "dummy_generator: ${nevents} events, seed ${seed}, output ${output}, exit code ${exitcode}"
{
  echo "HepMC::Version 3.03.01"
  echo "HepMC::Asciiv3-START_EVENT_LISTING"
  for ((i = 0; i < nevents; i++)); do
    echo "E $((seed * 1000 + i)) 1 4"
    echo "U GEV MM"
    echo "P 1 0 11 0 0 120 120 0.000511 4"
    echo "P 2 0 -11 0 0 -120 120 0.000511 4"
    echo "V -1 0 [1,2]"
    echo "P 3 -1 13 30 40 109.0871 119.99995 0.105658 1"
    echo "P 4 -1 -13 -30 -40 -109.0871 119.99995 0.105658 1"
  done
  echo "HepMC::Asciiv3-END_EVENT_LISTING"
} > "${output}"
exit "${exitcode}"
