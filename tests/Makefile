# minibinder tests, with GoogleTest (gtest-devel on Fedora, libgtest-dev on Debian).
#
#   make unit       build the library's unit tests, which need no driver
#   make driver     build the driver's tests, which need /dev/minibinder
#   make run-unit   build and run the unit tests
#
# The driver tests normally run in a VM, see scripts/run-vm-tests.sh. Adding a
# test is just adding a .cpp file to unit/ or driver/.

SELF_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
include $(SELF_DIR)/../common.mk

BUILD := $(SELF_DIR)/build

# The unit tests compile the library again, to run all of it with sanitizers.
SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all
GTEST    := -lgtest_main -lgtest -pthread

LIB_OBJS    := $(patsubst $(LIB_DIR)/%.cpp,$(BUILD)/lib/%.o,$(wildcard $(LIB_DIR)/*.cpp))
UNIT_OBJS   := $(patsubst $(SELF_DIR)/%.cpp,$(BUILD)/%.o,$(wildcard $(SELF_DIR)/unit/*.cpp))
DRIVER_OBJS := $(patsubst $(SELF_DIR)/%.cpp,$(BUILD)/%.o,$(wildcard $(SELF_DIR)/driver/*.cpp))

.PHONY: all unit driver run-unit clean FORCE

all: unit driver
unit: $(BUILD)/unit_tests
driver: $(BUILD)/driver_tests

run-unit: unit
	$(TOP_DIR)/scripts/run-unit-tests.sh '$(or $(FILTER),*)'

$(LIB_OBJS) $(UNIT_OBJS): LOCAL_CXXFLAGS := $(SANITIZE) -I$(LIB_DIR)/include
# LibraryTest.cpp runs the library on the real driver.
$(DRIVER_OBJS): LOCAL_CXXFLAGS := -I$(LIB_DIR)/include

$(BUILD)/lib/%.o: $(LIB_DIR)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(ALL_CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/%.o: $(SELF_DIR)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(ALL_CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/unit_tests: $(LIB_OBJS) $(UNIT_OBJS)
	$(CXX) $(SANITIZE) $(LDFLAGS) $^ -o $@ $(GTEST)

$(BUILD)/driver_tests: $(DRIVER_OBJS) $(STATIC_LIB)
	$(CXX) $(LDFLAGS) $^ -o $@ $(GTEST)

# The library's own Makefile decides whether to rebuild.
$(STATIC_LIB): FORCE
	$(MAKE) -C $(LIB_DIR)

FORCE:

clean:
	$(RM) -r $(BUILD)

-include $(LIB_OBJS:.o=.d) $(UNIT_OBJS:.o=.d) $(DRIVER_OBJS:.o=.d)
