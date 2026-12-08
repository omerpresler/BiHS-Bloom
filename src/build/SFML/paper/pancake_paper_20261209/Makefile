include Makefile.prj.inc
include ../../Makefile.com.inc
include ../../Makefile.exe.inc

TEST_CXXFLAGS = $(PROJ_TEST_CXXFLAGS) $(COMMON_CXXFLAGS) -g
TEST_LNFLAGS = $(PROJ_TEST_LNFLAGS) $(COMMON_LNFLAGS) -g
TEST_OBJS = $(patsubst %.cpp, $(TEST_OBJDIR)/%.o, $(TEST_SRC_CPP))

ABLATION_NAME = pancake12_idbihs_ablation
ABLATION_OBJDIR = $(ROOT)/objs/$(ABLATION_NAME)/release
ABLATION_SRC_CPP = paper/pancake_paper_20261209/Pancake12IDBiHSAblation.cpp
ABLATION_OBJS = $(patsubst %.cpp, $(ABLATION_OBJDIR)/%.o, $(ABLATION_SRC_CPP))

COMPARISON_NAME = bihs_comparison
COMPARISON_OBJDIR = $(ROOT)/objs/$(COMPARISON_NAME)/release
COMPARISON_SRC_CPP = \
	paper/pancake_paper_20261209/ComparisonDriver.cpp \
	paper/pancake_paper_20261209/Bloom.cpp
COMPARISON_OBJS = $(patsubst %.cpp, $(COMPARISON_OBJDIR)/%.o, $(COMPARISON_SRC_CPP))

$(TEST_OBJDIR)/%.o: %.cpp
	@echo "$(notdir $@) (test)"
	mkdir -p $(dir $@)
	$(CXX) -c $(TEST_CXXFLAGS) -o $@ $<

$(TEST_BINDIR)/$(TEST_NAME): $(TEST_OBJS) $(PROJ_TEST_DEP)
	@echo "Linking $@"
	mkdir -p $(dir $@)
	$(LN) -o $@ $(TEST_OBJS) $(PROJ_TEST_LIB) $(TEST_LNFLAGS)

test: $(TEST_BINDIR)/$(TEST_NAME)
	$(TEST_BINDIR)/$(TEST_NAME)

tests: test

$(ABLATION_OBJDIR)/%.o: %.cpp
	@echo "$(notdir $@) (Pancake-12 IDBiHS ablation)"
	mkdir -p $(dir $@)
	$(CXX) -c $(PROJ_REL_CXXFLAGS) $(COMMON_CXXFLAGS) -o $@ $<

$(REL_BINDIR)/$(ABLATION_NAME): $(ABLATION_OBJS) $(PROJ_REL_DEP)
	@echo "Linking $@"
	mkdir -p $(dir $@)
	$(LN) -o $@ $(ABLATION_OBJS) $(PROJ_REL_LIB) $(PROJ_REL_LNFLAGS) $(COMMON_LNFLAGS)

ablation: $(REL_BINDIR)/$(ABLATION_NAME)

$(COMPARISON_OBJDIR)/%.o: %.cpp
	@echo "$(notdir $@) (BiHS comparison)"
	mkdir -p $(dir $@)
	$(CXX) -c $(PROJ_REL_CXXFLAGS) $(COMMON_CXXFLAGS) -o $@ $<

$(REL_BINDIR)/$(COMPARISON_NAME): $(COMPARISON_OBJS) $(PROJ_REL_DEP)
	@echo "Linking $@"
	mkdir -p $(dir $@)
	$(LN) -o $@ $(COMPARISON_OBJS) $(PROJ_REL_LIB) $(PROJ_REL_LNFLAGS) $(COMMON_LNFLAGS)

comparison: $(REL_BINDIR)/$(COMPARISON_NAME)

.PHONY: test tests ablation comparison
