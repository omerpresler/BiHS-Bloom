#-----------------------------------------------------------------------------
# GNU Makefile for static libraries: project dependent part
#-----------------------------------------------------------------------------

NAME = pancake_paper_20261209
DBG_NAME = $(NAME)
REL_NAME = $(NAME)

ROOT = ../../../..
VPATH = $(ROOT)

DBG_OBJDIR = $(ROOT)/objs/$(NAME)/debug
REL_OBJDIR = $(ROOT)/objs/$(NAME)/release
TEST_OBJDIR = $(ROOT)/objs/$(NAME)/test
DBG_BINDIR = $(ROOT)/bin/debug
REL_BINDIR = $(ROOT)/bin/release
TEST_BINDIR = $(REL_BINDIR)

PROJ_CXXFLAGS = -I$(ROOT)/absmapalgorithms -I$(ROOT)/graphalgorithms -I$(ROOT)/gui -I$(ROOT)/simulation -I$(ROOT)/environments -I$(ROOT)/mapalgorithms -I$(ROOT)/algorithms -I$(ROOT)/generic -I$(ROOT)/utils -I$(ROOT)/graph -I$(ROOT)/search -I$(ROOT)/envutil

PROJ_DBG_CXXFLAGS = $(PROJ_CXXFLAGS)
PROJ_REL_CXXFLAGS = $(PROJ_CXXFLAGS)
PROJ_TEST_CXXFLAGS = $(PROJ_CXXFLAGS) -DSTP_BIHS_BLOOM_TEST

PROJ_DBG_LNFLAGS = -L$(DBG_BINDIR)
PROJ_REL_LNFLAGS = -L$(REL_BINDIR)
PROJ_TEST_LNFLAGS = -L$(TEST_BINDIR)

# Conda's Linux GCC toolchain links PIE executables by default, but hog2's
# static libraries are built as non-PIE objects. Link this executable in the
# traditional mode instead of requiring every library to be rebuilt with PIE.
ifeq ($(findstring Linux,$(shell uname -s)),Linux)
PROJ_DBG_LNFLAGS += -no-pie
PROJ_REL_LNFLAGS += -no-pie
PROJ_TEST_LNFLAGS += -no-pie
endif

PROJ_DBG_LIB = -lenvironments -lmapalgorithms -lalgorithms -lgraphalgorithms -lgui -lgraph -lutils -lenvutil -lenvironments -lutils
PROJ_REL_LIB = -lenvironments -lmapalgorithms -lalgorithms -lgraphalgorithms -lgui -lgraph -lutils -lenvutil -lenvironments -lutils
PROJ_TEST_LIB = -lenvironments -lmapalgorithms -lalgorithms -lgraphalgorithms -lgui -lgraph -lutils -lenvutil -lenvironments -lutils

PROJ_DBG_DEP = \
  $(DBG_BINDIR)/libutils.a \
  $(DBG_BINDIR)/libgraph.a \
  $(DBG_BINDIR)/libgui.a \
  $(DBG_BINDIR)/libenvironments.a \
  $(DBG_BINDIR)/libmapalgorithms.a \
  $(DBG_BINDIR)/libgraphalgorithms.a \
  $(DBG_BINDIR)/libalgorithms.a


PROJ_REL_DEP = \
  $(REL_BINDIR)/libutils.a \
  $(REL_BINDIR)/libgraph.a \
  $(REL_BINDIR)/libgui.a \
  $(REL_BINDIR)/libenvironments.a \
  $(REL_BINDIR)/libmapalgorithms.a \
  $(REL_BINDIR)/libgraphalgorithms.a \
  $(REL_BINDIR)/libalgorithms.a

PROJ_TEST_DEP = $(PROJ_REL_DEP)

ifeq ("$(OPENGL)", "STUB")
PROJ_DBG_LIB += -lSTUB
PROJ_REL_LIB += -lSTUB
PROJ_TEST_LIB += -lSTUB
PROJ_DBG_DEP +=   $(DBG_BINDIR)/libSTUB.a
PROJ_REL_DEP +=   $(REL_BINDIR)/libSTUB.a
PROJ_TEST_DEP +=   $(REL_BINDIR)/libSTUB.a
endif

default : all

SRC_CPP = \
	paper/pancake_paper_20261209/Driver.cpp \
	paper/pancake_paper_20261209/Bloom.cpp

TEST_NAME = $(NAME)_test
TEST_SRC_CPP = \
	paper/pancake_paper_20261209/test.cpp \
	paper/pancake_paper_20261209/Driver.cpp \
	paper/pancake_paper_20261209/Bloom.cpp
