# inFAMOUS 1 no PC: port nativo (Beta 1)

A sua cópia de PS3 do inFAMOUS 1, convertida em um jogo de PC de verdade. **Sem emulador.**

![Launcher](imagens/launcher.png)

**[Baixar a Beta 1](../../releases)** · Windows 10/11 · [English below](#english)

> Este projeto **não traz o jogo**. Você precisa da sua própria cópia de PS3. O instalador faz a conversão no seu PC.

## O que tem
- Resolução de 720p a 4K, DLSS, FSR 3 e FSR 1
- Geração de quadros (AMD FSR 3)
- Presets do Nativo ao PC fraco, com ajustes de sombras, objetos e imagem
- Menu dentro do jogo: **F2**, ou segure **L3 + R3** no controle
- Português de Portugal e inglês (os idiomas do disco europeu), troféus e saves

| | |
|---|---|
| ![Jogo](imagens/jogo1.jpg) | ![Jogo](imagens/jogo2.jpg) |

![Menu](imagens/menu.jpg)

## O que precisa
- inFAMOUS **europeu** de PS3 (testado com BCES00609), com o EBOOT.BIN original: pasta com PS3_GAME ou ISO descriptografada
- Windows 10 ou 11 de 64 bits e processador com AVX2
- Placa de vídeo com Vulkan 1.3 e driver atualizado
- 8 GB de RAM ou mais e 10 GB livres (mais 7 GB para copiar o jogo)

## Como instalar
1. Baixe o **inFamous.1.Beta.Setup.exe** em [Releases](../../releases) e abra.
2. Escolha a sua cópia do jogo.
3. O firmware do PS3 é baixado do site da Sony. Se já tiver o PS3UPDAT.PUP, pode usar o seu.
4. Clique em Instalar. A conversão levou cerca de 21 minutos em um Ryzen 5 2600.

O Windows pode avisar que o autor é desconhecido, porque o programa não tem assinatura digital.
SHA-256 do Setup: `b1cb38300b8aa9131e9fdd60be8988f1b92225e9f058ac1b4a856b7f7f9572c5`

## Desempenho
Ryzen 5 2600, RTX 3050 de 8 GB, 16 GB de RAM, com o OBS gravando e sem geração de quadros:

| | Resolução | Média | Variação |
|---|---|---|---|
| Este port (preset Nativo) | 1080p | 49 fps | 40 a 62 |
| RPCS3 | 720p | 37 fps | 32 a 45 |

São 17 segundos a partir da mesma esquina, em duas gravações separadas: o caminho não é idêntico.

## Problemas conhecidos
- Quedas de fps em lugares com muita gente. Quem limita costuma ser o processador.
- O som pode falhar quando o processador está no limite.
- DLSS e FSR abaixo de 100% podem deixar os personagens com defeitos. O preset Nativo é o mais limpo.
- Testado em um único PC. Instalar a partir de ISO ainda não foi testado.

Achou um erro? Abra uma [issue](../../issues) com o seu processador, placa de vídeo, preset e o que aconteceu.

## Créditos
- Base: [port de inFAMOUS 2 para PC](https://github.com/SamiEnazi/infamous2-port), de Sami Enazi e colaboradores (MIT)
- Motor: ps3recomp, de Ned Heller / sp00nznet e colaboradores (MIT)
- Adaptação para o inFAMOUS 1: Matheus Walysson
- NVIDIA DLSS e AMD FidelityFX, cada um com a sua licença, incluída no pacote

O código do motor usado vem dentro da instalação, em `app/engine`.

Projeto de fã, sem ligação com a Sony ou a Sucker Punch. O nome e o logotipo inFAMOUS são dos seus donos.

## English
Native PC port of inFAMOUS 1 (PS3), no emulator. **The game is not included**: you need your own European copy (tested with BCES00609).
Download the Setup from [Releases](../../releases), choose your game folder or decrypted ISO, and it converts the game on your PC (about 21 minutes on a Ryzen 5 2600). The PS3 firmware is downloaded from Sony.
Needs 64-bit Windows 10/11, an AVX2 processor, a Vulkan 1.3 graphics card, 8 GB of RAM and 10 GB free. In game, press F2 or hold L3 + R3 for the menu.
Known issues: fps drops in crowds, possible audio glitches when the CPU is maxed out, character artifacts with DLSS/FSR below 100%. Tested on one PC only; ISO install is untested.
Based on the [inFAMOUS 2 PC port](https://github.com/SamiEnazi/infamous2-port) by Sami Enazi and ps3recomp by Ned Heller (MIT). Not affiliated with Sony or Sucker Punch.
