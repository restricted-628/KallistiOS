.DEFAULT_GOAL := all
# Preserve ADX-first builds. The movie bundle stages the two standalone
# dependencies as well as the player. Keep recursive build trees distinct.
.PHONY: duck duck-test duck-sanitize duck-install tm2x tm2x-test tm2x-sanitize tm2x-install tm2x-examples
media_goal = $(if $(findstring -,$@),$(lastword $(subst -, ,$@)),sh4)
media_build = $(if $(BUILD),BUILD=$(abspath $(BUILD))/$(1))
.PHONY: kvx kvx-host kvx-test kvx-sanitize kvx-example kvx-banked
kvx kvx-host kvx-test kvx-sanitize kvx-example kvx-banked:
	$(MAKE) -C libKVX $(media_goal) $(call media_build,kvx)
duck duck-test duck-sanitize duck-install:
	$(MAKE) -C libDuck $(media_goal) $(call media_build,duck)
tm2x tm2x-test tm2x-sanitize tm2x-install:
	$(MAKE) -C libDuck $(media_goal) $(call media_build,duck)
	$(MAKE) -C libAFS $(media_goal) $(call media_build,afs)
	$(MAKE) -C libTM2X $(media_goal) $(call media_build,tm2x)
tm2x-examples:
	$(MAKE) -C libDuck example-sh4 $(call media_build,duck)
	$(MAKE) -C libTM2X example-sh4 $(call media_build,tm2x)

.PHONY: all sh4 test sanitize install clean tools tools-test tools-sanitize
all: sh4
sh4 test sanitize install:
	$(MAKE) -C libADX $@
clean:
	$(MAKE) -C libADX clean
	$(MAKE) -C tools clean
tools:
	$(MAKE) -C tools all
tools-test:
	$(MAKE) -C tools test
tools-sanitize:
	$(MAKE) -C tools sanitize
