################################################################################
# Package: k4Gen
################################################################################

find_package(HepMC3 REQUIRED)
find_package(Pythia8 COMPONENTS pythia8 pythia8tohepmc)
find_package(HepPDT REQUIRED)
find_package(EvtGen REQUIRED)

file(GLOB k4gen_plugin_sources src/components/*.cpp)
gaudi_add_module(k4Gen
                 SOURCES ${k4gen_plugin_sources}
                 LINK Gaudi::GaudiKernel 
                      ${HEPMC3_LIBRARIES}
                      k4FWCore::k4FWCore
                      HepPDT::heppdt
                      EvtGen::EvtGen
                      EvtGen::EvtGenExternal
                      EDM4HEP::edm4hep
                      ROOT::Hist
                      )

target_include_directories(k4Gen PUBLIC ${PYTHIA8_INCLUDE_DIRS} 
                                        ${HEPMC3_INCLUDE_DIR}
					${HEPMC_INCLUDE_DIR}
  $<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)


install(TARGETS k4Gen
  EXPORT k4GenTargets
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT bin
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT shlib
  COMPONENT dev)


include(CTest)

function(set_test_env _testname)
  set_property(TEST ${_testname} APPEND PROPERTY ENVIRONMENT
    LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}:$<TARGET_FILE_DIR:k4Gen>:$<TARGET_FILE_DIR:ROOT::Core>:$<TARGET_FILE_DIR:k4FWCore::k4FWCore>:$<TARGET_FILE_DIR:EDM4HEP::edm4hep>:$<TARGET_FILE_DIR:podio::podio>:$ENV{LD_LIBRARY_PATH}
    GAUDI_PLUGIN_PATH=$<TARGET_FILE_DIR:k4Gen>:$ENV{GAUDI_PLUGIN_PATH}
    PYTHONPATH=${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}/genConfDir:$<TARGET_FILE_DIR:k4FWCore::k4FWCore>/../python:$ENV{PYTHONPATH}
    PATH=$<TARGET_FILE_DIR:k4FWCore::k4FWCore>/../bin:$ENV{PATH}
    K4GEN=${CMAKE_CURRENT_LIST_DIR}/data
    )
endfunction()


add_test(NAME ParticleGun
               WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
               COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/options/particleGun.py
               )
set_test_env(ParticleGun)


add_test(NAME Pythia8Default
               WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
               COMMAND  k4run ${CMAKE_CURRENT_LIST_DIR}/options/pythia.py 
              )
set_test_env(Pythia8Default)

add_test(NAME Pythia8ExtraSettings
               WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
               COMMAND  k4run ${CMAKE_CURRENT_LIST_DIR}/options/pythia.py  --pythiaExtraSettings "Beams:idA = 13" "Beams:idB = -13"
              )
set_tests_properties(Pythia8ExtraSettings PROPERTIES
  PASS_REGULAR_EXPRESSION "We collide mu- with mu"
  )
set_test_env(Pythia8ExtraSettings)

add_test(NAME MDIreader
	      WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
	      COMMAND  k4run ${CMAKE_CURRENT_LIST_DIR}/options/mdireader_test.py
	      )
set_test_env(MDIreader)

add_test(NAME Pythia8Weights
               WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
               COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/options/pythiaWeights.py
              )
set_test_env(Pythia8Weights)
set_tests_properties(Pythia8Weights PROPERTIES FIXTURES_SETUP pythia_weights_output)

add_test(NAME Pythia8WeightsCheck
               WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
               COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_event_weights.py output_pythia_weights.root 42 Pythia8
              )
set_test_env(Pythia8WeightsCheck)
set_tests_properties(Pythia8WeightsCheck PROPERTIES FIXTURES_REQUIRED pythia_weights_output)

#--- ExternalGeneratorTool: a shell script stands in for the generator
foreach(_mode File Fifo)
  add_test(NAME ExternalGenDummy${_mode}
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/tests/externalGenerator_dummy.py --externalMode ${_mode}
          )
  set_test_env(ExternalGenDummy${_mode})
  set_tests_properties(ExternalGenDummy${_mode} PROPERTIES FIXTURES_SETUP external_dummy_${_mode})

  add_test(NAME ExternalGenDummy${_mode}Check
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_external_output.py output_dummy_${_mode}.root 10 DummyGenerator
                   --seed 42 --cpu-metadata DummyGen.DummyGenerator
          )
  set_test_env(ExternalGenDummy${_mode}Check)
  set_tests_properties(ExternalGenDummy${_mode}Check PROPERTIES FIXTURES_REQUIRED external_dummy_${_mode})

  # A failing generator has to fail the job, with its exit code in the message
  add_test(NAME ExternalGenDummy${_mode}ExitCode
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/tests/externalGenerator_dummy.py --externalMode ${_mode}
                   --dummyExitCode 3 --output output_dummy_exitcode_${_mode}.root
          )
  set_test_env(ExternalGenDummy${_mode}ExitCode)
  set_tests_properties(ExternalGenDummy${_mode}ExitCode PROPERTIES
    PASS_REGULAR_EXPRESSION "failed with exit code 3")

  # Too few events have to fail the job
  add_test(NAME ExternalGenDummy${_mode}TooFewEvents
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/tests/externalGenerator_dummy.py --externalMode ${_mode}
                   --dummyEvents 5 --output output_dummy_toofew_${_mode}.root
          )
  set_test_env(ExternalGenDummy${_mode}TooFewEvents)
  set_tests_properties(ExternalGenDummy${_mode}TooFewEvents PROPERTIES
    PASS_REGULAR_EXPRESSION "fewer events \\(5\\) than were requested \\(10\\)")

  # 10 events split over 3 parallel jobs (4, 3, 3 events with seeds 42, 43, 44), read in turn
  add_test(NAME ExternalGenDummy${_mode}Jobs3
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/tests/externalGenerator_dummy.py --externalMode ${_mode} --jobs 3
          )
  set_test_env(ExternalGenDummy${_mode}Jobs3)
  set_tests_properties(ExternalGenDummy${_mode}Jobs3 PROPERTIES FIXTURES_SETUP external_dummy_jobs3_${_mode})

  add_test(NAME ExternalGenDummy${_mode}Jobs3Check
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_external_output.py output_dummy_${_mode}_jobs3.root 10 DummyGenerator
                   --jobs 3 --seed 42 --cpu-metadata DummyGen.DummyGenerator
          )
  set_test_env(ExternalGenDummy${_mode}Jobs3Check)
  set_tests_properties(ExternalGenDummy${_mode}Jobs3Check PROPERTIES FIXTURES_REQUIRED external_dummy_jobs3_${_mode})

  # Jobs 1 and 2 of 3 fail (exit code = job index): the job has to fail and name the job
  add_test(NAME ExternalGenDummy${_mode}Jobs3ExitCode
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/tests/externalGenerator_dummy.py --externalMode ${_mode} --jobs 3
                   --dummyExitCode {jobIndex} --output output_dummy_jobs3_exitcode_${_mode}.root
          )
  set_test_env(ExternalGenDummy${_mode}Jobs3ExitCode)
  set_tests_properties(ExternalGenDummy${_mode}Jobs3ExitCode PROPERTIES
    PASS_REGULAR_EXPRESSION "\\(job [12]\\) failed with exit code [12]")
endforeach()

#--- ExternalGeneratorTool with Whizard, if it is available
find_program(WHIZARD_EXECUTABLE whizard)
if(WHIZARD_EXECUTABLE)
  foreach(_mode File Fifo)
    add_test(NAME WhizardExternal${_mode}
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
             COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/options/externalGenerator_whizard.py --externalMode ${_mode}
            )
    set_test_env(WhizardExternal${_mode})
    set_tests_properties(WhizardExternal${_mode} PROPERTIES
      FIXTURES_SETUP whizard_external_${_mode}
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${CMAKE_CURRENT_LIST_DIR}/scripts"
      TIMEOUT 600)

    add_test(NAME WhizardExternal${_mode}Check
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
             COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_external_output.py output_whizard_${_mode}.root 10 Whizard
                     --cpu-metadata WhizardGen.Whizard
            )
    set_test_env(WhizardExternal${_mode}Check)
    set_tests_properties(WhizardExternal${_mode}Check PROPERTIES FIXTURES_REQUIRED whizard_external_${_mode})
  endforeach()

  # Three Whizard processes in parallel, streamed
  add_test(NAME WhizardExternalFifoJobs3
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/options/externalGenerator_whizard.py --externalMode Fifo --jobs 3
          )
  set_test_env(WhizardExternalFifoJobs3)
  set_tests_properties(WhizardExternalFifoJobs3 PROPERTIES
    FIXTURES_SETUP whizard_external_jobs3
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${CMAKE_CURRENT_LIST_DIR}/scripts"
    TIMEOUT 600)

  add_test(NAME WhizardExternalFifoJobs3Check
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
           COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_external_output.py output_whizard_Fifo_jobs3.root 10 Whizard
                   --jobs 3 --cpu-metadata WhizardGen.Whizard
          )
  set_test_env(WhizardExternalFifoJobs3Check)
  set_tests_properties(WhizardExternalFifoJobs3Check PROPERTIES FIXTURES_REQUIRED whizard_external_jobs3)
else()
  message(STATUS "whizard not found: the WhizardExternal tests are not added")
endif()

#--- ExternalGeneratorTool with KKMCee, if it is available
find_program(KKMCEE_EXECUTABLE KKMCee)
if(KKMCEE_EXECUTABLE)
  # add_kkmc_test(<name> <output file> <number of jobs> <k4run arguments...>): the run plus two checks
  function(add_kkmc_test _name _output _jobs)
    add_test(NAME KKMCExternal${_name}
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
             COMMAND k4run ${CMAKE_CURRENT_LIST_DIR}/options/externalGenerator_kkmc.py ${ARGN}
            )
    set_test_env(KKMCExternal${_name})
    set_tests_properties(KKMCExternal${_name} PROPERTIES
      FIXTURES_SETUP kkmc_external_${_name}
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${CMAKE_CURRENT_LIST_DIR}/scripts"
      TIMEOUT 600)

    add_test(NAME KKMCExternal${_name}Check
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
             COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_external_output.py ${_output} 10 KKMCee
                     --jobs ${_jobs} --cpu-metadata KKMCeeGen.KKMCee
            )
    set_test_env(KKMCExternal${_name}Check)
    set_tests_properties(KKMCExternal${_name}Check PROPERTIES FIXTURES_REQUIRED kkmc_external_${_name})

    # The KKMCee weights and their names; event numbers 0..9 (renumbered with several jobs)
    add_test(NAME KKMCExternal${_name}WeightsCheck
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
             COMMAND python3 ${CMAKE_CURRENT_LIST_DIR}/tests/check_event_weights.py ${_output} 42 KKMCee
            )
    set_test_env(KKMCExternal${_name}WeightsCheck)
    set_tests_properties(KKMCExternal${_name}WeightsCheck PROPERTIES FIXTURES_REQUIRED kkmc_external_${_name})
  endfunction()

  add_kkmc_test(File output_kkmc_File.root 1 --externalMode File)
  add_kkmc_test(Fifo output_kkmc_Fifo.root 1 --externalMode Fifo)
  add_kkmc_test(FifoJobs3 output_kkmc_Fifo_jobs3.root 3 --externalMode Fifo --jobs 3)
else()
  message(STATUS "KKMCee not found: the KKMCExternal tests are not added")
endif()

install(PROGRAMS ${CMAKE_CURRENT_LIST_DIR}/scripts/k4gen-run-whizard ${CMAKE_CURRENT_LIST_DIR}/scripts/k4gen-run-kkmc
  DESTINATION ${CMAKE_INSTALL_BINDIR})

#--- Install the example options to the directory where the spack installation
#--- points the $K4GEN environment variable
install(DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/options
  DESTINATION ${CMAKE_INSTALL_DATADIR}/${CMAKE_PROJECT_NAME}/examples
  PATTERN "__init__.py" EXCLUDE)

file(GLOB k4gen_config_files data/*)
install(FILES ${k4gen_config_files}
  DESTINATION ${CMAKE_INSTALL_DATADIR}/${CMAKE_PROJECT_NAME}/
  )
