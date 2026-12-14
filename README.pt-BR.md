# XeGuC

**Firmware GuC 70 da Intel para a iGPU Gen12 Xe-LP no macOS** · [English](README.md)

No Alder Lake / Raptor Lake, a iGPU roda no macOS pelo [WhateverXe](https://github.com/b00t0x/WhateverXe) e pelo driver `AppleIntelTGLGraphics` da Apple. Esse driver pode entregar o escalonamento da GPU ao microcontrolador GuC, mas só conhece o firmware GuC 33 com que foi compilado, que não carrega nessas GPUs. Por isso a configuração comum força o escalonador do host com `-disablegfxfirmware`.

O XeGuC é um plugin do [Lilu](https://github.com/acidanthera/Lilu) que faz o caminho do firmware funcionar com o GuC 70 atual da Intel (o firmware que o Linux usa nessas GPUs). Ele carrega o GuC 70 no lugar do blob da Apple e fala a interface do GuC 70: registro e envio de contextos, buffers CT, reset e recuperação dos motores, repouso. O firmware também assume a frequência da GPU (SLPC) e, opcionalmente, o RC6.

> **Aviso:** o XeGuC altera o `AppleIntelTGLGraphics` em endereços fixos, cada um conferido byte a byte antes. Foi testado em **uma máquina**: i5-13450HX (UHD 0xA78B), **macOS 26.7.3 (25G342)**, WhateverXe Graphics 0.4.6 (`AppleIntelTGLGraphics` 16.0.32). Se um ponto não bater, o driver fica no modo firmware sem um GuC utilizável e dá panic no boot. Tenha um pendrive de resgate. Para voltar, ponha `-disablegfxfirmware` nos boot-args.

## Escalonadores

O driver da Apple tem dois escalonadores por firmware. O XeGuC roda os dois sobre o GuC 70.

| | Escalonador 3 (`IGGuC`), **recomendado, beta** | Escalonador 4 (`IGScheduler4`), padrão |
|---|---|---|
| Boot-arg | `-xeguc-modo3` | nenhum |
| Ordem entre os apps | no host, antes de o trabalho chegar à GPU (como faz o firmware da própria Apple) | `MI_SEMAPHORE_WAIT` dentro do trabalho da GPU |
| Computação pesada (Vision, Metal) | a interface continua fluida; dez Vision ao mesmo tempo, ou cinco + vídeo 4K + Prime Video: 0 CAT, 0 resets, 0 travas (com a camada G15 do Metal) | um Vision só deixa a máquina toda lenta |
| Depois de um reset de motor do GuC | se recupera (recarrega o GuC e registra os contextos de novo) | se recupera (`gpuRestart`) |
| Testado | 3 máquinas desde a 0.2.0 (RPL-HX UHD, ADL-S UHD 770, TGL Iris Xe) | várias máquinas, desde a 0.1.0 |

Comum aos dois: SLPC 300-1450 MHz, power gating de mídia, Metal, vídeo (Safari 4K, Chrome), repouso. No escalonador 3, o GuC 70 é suspenso antes do repouso e recarregado ao acordar, inclusive quando o repouso reseta a GT (S0ixStandby).

## Requisitos

- Lilu 1.6.4 ou mais novo.
- WhateverXe com suporte ao XeGuC, de [rodgod-rr/WhateverXe](https://github.com/rodgod-rr/WhateverXe), ramo `modo3-oficial` (serve para os dois escalonadores; o `g15-guc70` só para o 4). O WhateverXe oficial ainda não suporta o XeGuC.
- Pacote WhateverXe Graphics 0.4.4 ou 0.4.6. Para computação Metal (Vision, Texto ao Vivo) no escalonador 3, também a camada G15 de [rodgod-rr/WhateverXe-Graphics](https://github.com/rodgod-rr/WhateverXe-Graphics), ramo `g15` (prefetch da binding table, STATE_BASE_ADDRESS do compute em todo despacho e invalidação dos caches de estado: as correções dos CAT sob computação pesada; rode `sudo bash g15/tools/aplicar.sh`).
- **Sem** `-disablegfxfirmware` nos boot-args.

## Instalação

1. Baixe o zip em [Releases](https://github.com/rodgod-rr/XeGuC/releases) (ou em `dist/`).
2. Copie `XeGuC.kext` e `XeGuCFirmware.kext` para `EFI/OC/Kexts`.
3. No `config.plist` → `Kernel` → `Add`, depois do Lilu e do WhateverXe: `XeGuC.kext` e depois `XeGuCFirmware.kext`.
4. Tire o `-disablegfxfirmware` dos boot-args. Para o escalonador 3, ponha `-xeguc-modo3 -xeguc-nogucrc`.
5. Reinicie e confira:

```
ioreg -l -d1 -w0 | grep -oE '"(XeGuC|G15Guc70|G15Sched4|G15M3Vigia)" = [^,}]{0,60}'
sysctl debug.g15g70slpc_info
```

Esperado: `"XeGuC" = "Swapped70 70.49.5 (wait 0 ms)"`, `"G15Guc70" = "External"`, SLPC `RUNNING`. No escalonador 3, `G15Sched4` mostra `Requested3` e o segundo valor do `G15M3Vigia` (travas) deve ficar em 0.

## Boot-args

| Boot-arg | Efeito |
|---|---|
| `-xeguc-modo3` | escalonador 3 (`IGGuC`) em vez do 4 |
| `-xeguc-nogucrc` | RC6 pelo driver (framebuffer) em vez do GuC; recomendado com o escalonador 3, como num Mac |
| `-xeguc-noslpc` | frequência da GPU pelo driver em vez do GuC |
| `-xeguc-nopg` | não grava o power gating (`0xA210` fica como o driver deixou) |
| `-xegucoff` | o XeGuC não inicia; ponha também `-disablegfxfirmware` |

Só no escalonador 3:

| Boot-arg | Efeito |
|---|---|
| `xeguc-modo3-panicn=N` | panic com o estado da fila e dos motores no N-ésimo `eventTimeout` da Apple (padrão 0 = nunca; use 3 para reportar uma trava) |
| `-xeguc-modo3-nofinwait` | sem a espera (até 2 ms) de o contexto de render anterior fechar antes de um envio |
| `-xeguc-modo3-novigia` | sem a vigia de 250 ms que religa um contexto parado com o motor ocioso |
| `-xeguc-modo3-noslotflush` | leitura do slot de stamp sem `clflush` |
| `wexg15gucpt=<us>` | prazo de preempção do GuC por contexto (padrão 5 s no escalonador 3, 640 ms no 4); com 640 ms os walkers longos do compute eram resetados |
| `-xeguc-h2gstrict` | panic quando o GuC recusa um mode-set ou deregister de um contexto que ele não conhece mais depois de uma recuperação (padrão: conta e segue) |
| `-xeguc-no-sleepfix` | escalonador 3: não suspende o GuC 70 antes do repouso (nem força a recarga ao acordar) |
| `-xeguc-no-wakefix` | escalonador 3: não recarrega o GuC 70 antes do `IGGuC::systemDidWake` quando ele acorda sem GuC rodando |

Só no escalonador 4:

| Boot-arg | Efeito |
|---|---|
| `-xeguc-finwait` | espera (até 1 ms) o contexto de render anterior fechar antes de um envio |
| `-xeguc-no-fastv8h` | sem a passagem direta do próprio stamp e o despertar pela conclusão da GPU |
| `-xeguc-no-e7htfix` | sem a correção da recuperação com o contexto parado em `RING_HEAD == RING_TAIL` |

Diagnóstico: `-xeguc-no-c000fix` (a vigia dá panic na primeira leitura do `GUC_STATUS` sem READY), `-xegucnochk` (sem o panic quando o modo firmware não armou), `-xeguc-ccs` (mantém o motor de computação da Apple; dá panic ao entrar na sessão, só para depuração). As chaves do desenvolvimento (`-wex-g15-guc70-*`) estão em `src/kern_guc70.cpp`.

## Propriedade `XeGuC`

| Valor | Significado |
|---|---|
| `Loaded` → `Armed` | iniciado; driver encontrado e conferido |
| `Swapped70 70.x.y (wait N ms)` | GuC 70 carregado no lugar do GuC 33 da Apple |
| `FwMissing` | o XeGuCFirmware.kext não carregou |
| `FwBadCss`, `FwBadSizes`, `FwNotV70` | arquivo de firmware inutilizável |
| `TglSitesMismatch`, `SitesMismatch`, `BlobNotV33` | outra versão do `AppleIntelTGLGraphics` |
| `Off (-disablegfxfirmware)` | desligado: escalonador do host |

## Compilar

```
DEPS=/caminho/das/deps bash build.sh
```

`DEPS` tem o [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) e um build do `Lilu.kext`. Saída em `build/`. Mudanças por versão: [CHANGELOG.md](CHANGELOG.md).

## Firmware e licença

`firmware/tgl_guc_70.bin` é o arquivo da Intel do [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git) (`i915/tgl_guc_70.bin`), redistribuído sem modificação sob a [LICENSE.i915](firmware/LICENSE.i915); veja [WHENCE](firmware/WHENCE).

XeGuC: MIT ([LICENSE](LICENSE)). A interface do GuC segue os drivers i915/xe do Linux (MIT).
