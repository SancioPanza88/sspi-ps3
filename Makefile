#---------------------------------------------------------------------------------
# SSPI PS3 - Super Simple Package Installer, porting per PlayStation 3 (PSL1GHT)
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error "Imposta PSL1GHT nell'ambiente: export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

#---------------------------------------------------------------------------------
TARGET		:=	SSPI-PS3
BUILD		:=	build
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=	source
PKGFILES	:=	$(CURDIR)/pkgfiles

TITLE		:=	SSPI PS3 - Super Simple Package Installer
APPID		:=	SSPI00001
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000
ICON0		:=	$(CURDIR)/pkgfiles/ICON0.PNG
SFOXML		:=	$(CURDIR)/sfo.xml

VERSION		?=	1.0.0
BUILD_ID	?=	local

#---------------------------------------------------------------------------------
CFLAGS		=	-O2 -Wall -Wno-unused-function -std=gnu99 -mcpu=cell $(MACHDEP) $(INCLUDE) \
			-DSSPI_PS3 -DCURL_STATICLIB -DSSPI_VERSION=\"$(VERSION)\" -DSSPI_BUILD=\"$(BUILD_ID)\"
CXXFLAGS	=	-O2 -Wall -mcpu=cell $(MACHDEP) $(INCLUDE)
LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS		:=	-lcurl -lpolarssl -lzip -lz -lunrar -lun7zip -lstdc++ -lsysfs \
			-lrsx -lgcm_sys -lio -lnet -lnetctl -lsysutil -lsysmodule -lrt -llv2 -lm

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)
export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

# platform_host.c serve solo per i test su PC
CFILES		:=	$(filter-out platform_host.c,$(CFILES))

export LD	:=	$(CXX)

export OFILES	:=	$(addsuffix .o,$(BINFILES)) $(CPPFILES:.cpp=.o) $(CFILES:.c=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
			$(LIBPSL1GHT_INC) -I$(CURDIR)/$(BUILD) -I$(PORTLIBS)/include

export LIBPATHS	:=	$(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib

.PHONY: $(BUILD) clean pkg

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self $(OUTPUT)*.pkg

pkg: $(BUILD) $(OUTPUT).pkg

#---------------------------------------------------------------------------------
else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf:	$(OFILES)

-include $(DEPENDS)

endif
