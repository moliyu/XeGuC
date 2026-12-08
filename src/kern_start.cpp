//  XeGuC: Intel GuC firmware 70 (with SLPC and GuC RC6) for the Gen12 Xe-LP iGPU on macOS, on top of Apple's
//  AppleIntelTGLGraphics 16.0.0 (WhateverXe Graphics package). Lilu plugin.
//  Copyright (c) 2026 Rodrigo Lacerda Rangel Santos. MIT License (see LICENSE).
//
//  This file: plugin entry, firmware swap and boot checks. The firmware is NOT in this kext: it comes from
//  XeGuCFirmware.kext (property "XeGuCFirmware" in the IORegistry). On IGHardwareGuC::withOptions (called by
//  IGScheduler4::loadFirmware before the ADS and loadGuCBinary) the GuC 70 binary is copied over Apple's GuC 33 blob
//  (+0xE0400) and the 3 fixed sizes in loadGuCBinary are updated. Everything else (ADS, CT buffers, submission, reset,
//  sleep, SLPC, GuC RC6, power gating) is in kern_guc70.cpp.
//  On by default. With -disablegfxfirmware (host scheduler) it stays off; -xegucoff (Lilu) does not start it at all.
//  Status: IORegistry root "XeGuC" (text) and "XeGuCInfo" (version, dma size, size, wait ms).
//  Note: most inline comments are development notes in Portuguese.
#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#include <Headers/kern_devinfo.hpp>
#include <IOKit/pci/IOPCIDevice.h>
#include "kern_guc70.hpp"

static const char *bootargOff[] {"-xegucoff"};
static const char *bootargDebug[] {"-xegucdbg"};

static const char *gTglPath[] {"/System/Library/Extensions/AppleIntelTGLGraphics.kext/Contents/MacOS/AppleIntelTGLGraphics"};
KernelPatcher::KextInfo xegucTgl {"com.apple.driver.AppleIntelTGLGraphics", gTglPath, arrsize(gTglPath), {true}, {},
	KernelPatcher::KextInfo::Unloaded};

// AppleIntelTGLGraphics 16.0.0 (Graphics 0.4.4): blob do GuC 33 e os 3 pontos com 0x66200 fixo no loadGuCBinary:
// memcpy (0x2015D), leitura da RSA para 0xC200 (0x20245), DMA_COPY_SIZE 0xC310 (0x20261).
static constexpr mach_vm_address_t kBlob = 0xE0400;
static constexpr size_t kBlobMax = 0x66300;
static const uint8_t kS1[5] {0xba, 0x00, 0x62, 0x06, 0x00};
static const uint8_t kS2[8] {0x42, 0x8b, 0xbc, 0x3e, 0x00, 0x62, 0x06, 0x00};
static const uint8_t kS3[10] {0xc7, 0x80, 0x10, 0xc3, 0x00, 0x00, 0x00, 0x62, 0x06, 0x00};
static const struct {mach_vm_address_t at; const uint8_t *f; size_t n; size_t imm;} kSites[] {
	{0x2015D, kS1, sizeof(kS1), 1}, {0x20245, kS2, sizeof(kS2), 4}, {0x20261, kS3, sizeof(kS3), 6}};

static mach_vm_address_t gTglBase {};
static mach_vm_address_t gOrgWithOptions {};
static uint32_t gInfo[4] {};   // versao, dma, tamanho, espera ms
static bool gDone {};
static uint32_t gProcessed {};   // 1 = processTgl rodou, 2 = chegou ao xegucProcessTgl, 3 = voltou dele

static void status(const char *s) {
	IORegistryEntry::getRegistryRoot()->setProperty("XeGuC", s);
	SYSLOG("xeguc", "%s", s);
}

static uint32_t rd32(const uint8_t *p, size_t o) { uint32_t v; memcpy(&v, p + o, 4); return v; }

// Copia o firmware 70 sobre o blob 33 e troca os tamanhos. Devolve o texto do estado.
static const char *swapFirmware() {
	auto t0 = mach_absolute_time();
	auto match = IOService::serviceMatching("XeGuCFirmware");
	if (!match) return "NoMatchDict";
	auto svc = IOService::waitForMatchingService(match, 2000ULL * 1000 * 1000);
	match->release();
	uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns); gInfo[3] = static_cast<uint32_t>(ns / 1000000);
	if (!svc) return "FwMissing";
	const char *st = "FwBadProperty";
	auto data = OSDynamicCast(OSData, svc->getProperty("XeGuCFirmware"));
	if (data) {
		auto fw = static_cast<const uint8_t *>(data->getBytesNoCopy());
		const size_t len = data->getLength();
		st = nullptr;
		if (!fw || len < 0x80 || rd32(fw, 0) != 6 || rd32(fw, 0x10) != 0x8086) st = "FwBadCss";
		uint32_t hdw = 0, sdw = 0, key = 0, mod = 0, ex = 0, ver = 0, dma = 0;
		if (!st) {
			hdw = rd32(fw, 4); sdw = rd32(fw, 0x18); key = rd32(fw, 0x1C); mod = rd32(fw, 0x20); ex = rd32(fw, 0x24); ver = rd32(fw, 0x40);
			if ((hdw - key - mod - ex) * 4 != 0x80) st = "FwBadCss";
		}
		if (!st) {
			dma = 0x80 + (sdw - hdw) * 4;
			if (key * 4 != 0x100 || sdw <= hdw || dma + 0x100 > len || len > kBlobMax || (dma & 3)) st = "FwBadSizes";
			else if (((ver >> 16) & 0xFF) != 70) st = "FwNotV70";
		}
		auto dst = reinterpret_cast<uint8_t *>(gTglBase + kBlob);
		if (!st && (dst[0] != 6 || rd32(dst, 0x40) != 0x00210003)) st = ((rd32(dst, 0x40) >> 16) & 0xFF) == 70 ? "AlreadyV70" : "BlobNotV33";
		if (!st) for (auto &x : kSites) if (memcmp(reinterpret_cast<void *>(gTglBase + x.at), x.f, x.n)) st = "SitesMismatch";
		if (!st && MachInfo::setKernelWriting(true, KernelPatcher::kernelWriteLock) != KERN_SUCCESS) st = "NoWrite";
		if (!st) {
			memcpy(dst, fw, len); memset(dst + len, 0, kBlobMax - len);
			for (auto &x : kSites) memcpy(reinterpret_cast<uint8_t *>(gTglBase + x.at + x.imm), &dma, 4);
			MachInfo::setKernelWriting(false, KernelPatcher::kernelWriteLock);
			st = rd32(dst, 0x40) == ver ? "Swapped70" : "CopyFailed";
			gInfo[0] = ver; gInfo[1] = dma; gInfo[2] = static_cast<uint32_t>(len);
		}
	}
	svc->release();
	return st;
}

static void *wrapWithOptions(void *accel) {
	if (!gDone) {
		gDone = true;
		const char *st = swapFirmware();
		char buf[96];
		snprintf(buf, sizeof(buf), "%s %u.%u.%u (wait %u ms)", st, (gInfo[0] >> 16) & 0xFF, (gInfo[0] >> 8) & 0xFF,
			gInfo[0] & 0xFF, gInfo[3]);
		status(buf);
		IORegistryEntry::getRegistryRoot()->setProperty("XeGuCInfo", gInfo, sizeof(gInfo));
		// 9B.4 (05/12): 1o boot com o GuC 70 inteiro aqui panicou no "GUC Binary Load Failure" da Apple (o patch do
		// diagnostico do sched4 nao estava no lugar) e o log nao ficou gravado. Antes do loadGuCBinary: se o modo 70 nao
		// ficou armado, panic com o estado de cada peca em vez da falha muda da Apple. -xegucnochk desliga.
		if (!checkKernelArgument("-xegucnochk")) {
			auto root = IORegistryEntry::getRegistryRoot();
			auto str = [&](const char *k) -> const char * {
				auto o = root->getProperty(k);
				if (auto st = OSDynamicCast(OSString, o)) return st->getCStringNoCopy();
				if (auto b = OSDynamicCast(OSBoolean, o)) return b->isTrue() ? "true" : "false";
				return o ? "?" : "ausente";
			};
			const char *diag = str("G15Sched4Diag"), *g70 = str("G15Guc70"), *ads = str("G15GucAdsRouted");
			if (strcmp(diag, "Ready") || strcmp(g70, "External") || strcmp(ads, "true"))
				panic("XeGuC 9B.4: modo 70 nao armado: XeGuC=%s Sched4Diag=%s G15Guc70=%s AdsRouted=%s HangRouted=%s E3=%s "
					"Trace=%s NoCCS=%s processTgl=%u", buf, diag, g70, ads, str("G15GucHangRouted"), str("G15Guc70E3"),
					str("G15Guc70Trace"), str("G15NoCCS"), gProcessed);
		}
	}
	return FunctionCast(wrapWithOptions, gOrgWithOptions)(accel);
}

static void processTgl(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
	gProcessed = 1;
	if (size < kBlob + kBlobMax) { status("TglSize"); return; }
	for (auto &x : kSites)
		if (memcmp(reinterpret_cast<void *>(address + x.at), x.f, x.n)) { status("TglSitesMismatch (versao do TGL?)"); return; }
	gTglBase = address;
	KernelPatcher::RouteRequest r {"__ZN13IGHardwareGuC11withOptionsEP16IntelAccelerator", wrapWithOptions, gOrgWithOptions};
	const bool ok = patcher.routeMultiple(index, &r, 1, address, size);
	patcher.clearError();
	status(ok ? "Armed" : "RouteFailed");
	// 9B.4: o resto do GuC 70 (ADS, CTB, envio, recuperacao, repouso, SLPC/GuCRC/PG), movido do WEX
	gProcessed = 2;
	xegucProcessTgl(patcher, index, address, size);
	gProcessed = 3;
}

PluginConfiguration ADDPR(config) {
	xStringify(PRODUCT_NAME),
	parseModuleVersion(xStringify(MODULE_VERSION)),
	LiluAPI::AllowNormal,
	bootargOff,
	arrsize(bootargOff),
	bootargDebug,
	arrsize(bootargDebug),
	nullptr,
	0,
	KernelVersion::Ventura,
	KernelVersion::Tahoe,
	[]() {
		// 9B.5: ligado por padrao. Com -disablegfxfirmware o driver da Apple fica no escalonador do host (sem GuC) e o
		// XeGuC nao tem o que fazer. O WEX ve "XeGuC" no IORegistry (sem "Off") e entra no modo firmware sozinho.
		if (checkKernelArgument("-disablegfxfirmware")) { status("Off (-disablegfxfirmware)"); return; }
		if (checkKernelArgument("-xeguc-noslpc"))
			IORegistryEntry::getRegistryRoot()->setProperty("XeGuCNoSLPC", true);
		status("Loaded");
		// 9B.4: GuC vivo do boot anterior (reboot quente) resetado antes do FB/acelerador, como o processKernel do WEX fazia
		lilu.onPatcherLoadForce([](void *, KernelPatcher &) {
			if (auto di = DeviceInfo::create()) {
				xegucSanitize(OSDynamicCast(IOPCIDevice, di->videoBuiltin));
				DeviceInfo::deleter(di);
			}
			xegucRegSysctls();
		});
		lilu.onKextLoadForce(&xegucTgl, 1, [](void *, KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
			if (index == xegucTgl.loadIndex) processTgl(patcher, index, address, size);
		});
	},
};
