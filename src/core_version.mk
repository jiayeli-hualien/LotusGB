# Shared core version for both libretro cores. Include after build_dir,
# build_dir_stamp and CPPFLAGS are defined.
#
# Resolution order:
#   1. LOTUS_CORE_VERSION from the environment or make command line
#      (the release workflow passes the tag, e.g. core-v0.1.7; the
#      core-v prefix is stripped).
#   2. An exact core-v* git tag on HEAD (local release checkout).
#   3. The next release version for untagged builds. The version
#      string is a Netplay compatibility key: it stays stable between
#      releases and is bumped only at release.
#
# The resolved version is compiled in as LOTUS_CORE_VERSION (reported as
# library_version) and written into the built .info display_version, so
# the binary and its .info always agree instead of both saying "0.1".
_lotus_version_input := $(strip $(LOTUS_CORE_VERSION))
ifeq ($(_lotus_version_input),)
_lotus_version_input := $(shell git describe --tags --exact-match \
	--match 'core-v*' 2>/dev/null)
endif
LOTUS_CORE_VERSION := $(patsubst core-v%,%,$(_lotus_version_input))
ifeq ($(LOTUS_CORE_VERSION),)
LOTUS_CORE_VERSION := 0.1.13
endif
# Validate with make functions only: the version is interpolated into
# compiler and sed commands, so restrict it to a safe charset starting
# with a letter or digit.
_lotus_version_rest := $(LOTUS_CORE_VERSION)
$(foreach c,0 1 2 3 4 5 6 7 8 9 a b c d e f g h i j k l m n o p q r s t \
	u v w x y z A B C D E F G H I J K L M N O P Q R S T U V W X Y Z . + -,\
	$(eval _lotus_version_rest := $(subst $c,,$(_lotus_version_rest))))
ifneq ($(_lotus_version_rest),)
$(error Invalid LOTUS_CORE_VERSION '$(LOTUS_CORE_VERSION)'; \
	use letters, digits, '.', '+' and '-')
endif
ifneq ($(filter .% +-% -%,$(LOTUS_CORE_VERSION)),)
$(error Invalid LOTUS_CORE_VERSION '$(LOTUS_CORE_VERSION)'; \
	it must start with a letter or digit)
endif

# override so the define survives command-line CPPFLAGS (macOS release job).
override CPPFLAGS += -DLOTUS_CORE_VERSION=\"$(LOTUS_CORE_VERSION)\"

# Stamp file: rewritten only when the version changes, so switching
# between dev and a release version rebuilds the core and .info instead
# of silently keeping the previous version string.
core_version_stamp := $(build_dir)/.core-version
.PHONY: lotus-core-version-force
$(core_version_stamp): lotus-core-version-force | $(build_dir_stamp)
	@tmp="$@.tmp.$$$$"; \
	printf '%s\n' '$(LOTUS_CORE_VERSION)' > "$$tmp"; \
	if cmp -s "$$tmp" "$@"; then rm -f "$$tmp"; else mv -f "$$tmp" "$@"; fi
