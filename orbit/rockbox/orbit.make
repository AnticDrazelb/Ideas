#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# ORBIT: a modern music interface for the iPod nano (2nd gen).

ORBITSRCDIR := $(APPSDIR)/plugins/orbit
ORBITBUILDDIR := $(BUILDDIR)/apps/plugins/orbit

ROCKS += $(ORBITBUILDDIR)/orbit.rock

ORBIT_SRC := $(call preprocess, $(ORBITSRCDIR)/SOURCES)
ORBIT_OBJ := $(call c2obj, $(ORBIT_SRC))

OTHER_SRC += $(ORBIT_SRC)

# Device sizing: 64 px covers, no second backdrop for crossfades, a small
# half-size cover cache, and room for a 4000-song library.
ORBITFLAGS = $(filter-out -O%,$(PLUGINFLAGS)) -O2 \
	-DORBIT_DEVICE -DART=64 -DORBIT_LOWMEM -DORBIT_HALF_CACHE=8 \
	-DORBIT_MAX_TRACKS=4000 -DORBIT_MAX_ALBUMS=1024

$(ORBITBUILDDIR)/orbit.rock: $(ORBIT_OBJ)

$(ORBITBUILDDIR)/%.o: $(ORBITSRCDIR)/%.c $(ORBITSRCDIR)/orbit.make
	$(SILENT)mkdir -p $(dir $@)
	$(call PRINTS,CC $(subst $(ROOTDIR)/,,$<))$(CC) $(ORBITFLAGS) -c $< -o $@
