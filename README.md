# inFAMOUS 1 no PC: port nativo (Beta 2)

A sua cópia de PS3 do inFAMOUS 1, convertida em um jogo de PC de verdade. **Sem emulador.**
Por **Matheus Walysson**, com base no [infamous-port de SamiEnazi](https://github.com/SamiEnazi/infamous-port) (MIT).

**[Baixar](../../releases)** · Windows 10/11 · [English below](#english)

![O port rodando](imagens/jogo1.jpg)

> Este projeto **não traz o jogo**. Você precisa da sua própria cópia de PS3. O instalador faz a conversão no seu PC.

## O que mudou da Beta 1
- **Base nova e mais rápida**, a de SamiEnazi. No mesmo PC, save, trajeto e ajustes (1080p, sem geração de quadros):

| Ryzen 5 2600 + RTX 3050 | Beta 1 | Base da Beta 2 |
|---|---|---|
| Rua | 49 a 59 fps | 128 a 150 fps |
| Grade e trilhos | 59 a 76 fps | 134 a 169 fps |

- **Geração de quadros (AMD FSR 3)** no menu F2, trazida da Beta 1. Com ela ligada, o jogo para em 90 quadros próprios (até 180 na tela).
- **O mesmo launcher e o mesmo menu da Beta 1**, em português do Brasil, com opções novas: pessoas e carros na rua, resolução dinâmica, volumes separados.
- **Atualização automática:** o launcher procura versões novas nesta página, baixa, confere o arquivo por SHA-256 e instala sozinho. Dá para desligar em **Atualizar sozinho**.
- Os saves da Beta 1 podem ser importados.

| Launcher | Menu do jogo (F2) |
|---|---|
| ![Launcher](imagens/launcher.png) | ![Menu](imagens/menu.jpg) |

## Como instalar
1. Baixe o **inFamous 1 Beta 2 Setup.exe** em [Releases](../../releases) e abra.
2. Escolha a sua cópia: a pasta que contém PS3_GAME, o EBOOT.BIN, a imagem de disco (.iso) ou o pacote da PSN (.pkg).
3. Clique em **Instalar** e, no fim, em **Jogar**. Se a instalação parar no meio, abra de novo: ela continua.

O Windows pode avisar que o autor é desconhecido, porque o programa não tem assinatura digital.
No jogo: **F2** (ou segurar **L3+R3** ou **SELECT+START**) abre o menu, **F1** mostra o contador de fps, **Alt+Enter** troca a tela cheia.

**Saves da Beta 1:** no launcher, clique em **Importar saves...** e escolha a pasta da Beta 1.

**Já tem a Beta 1?** Ela não se atualiza sozinha. Instale a Beta 2 em outra pasta e importe os saves.

A instalação levou cerca de 9 minutos em um Ryzen 5 2600. O jogo precisa de Windows de 64 bits, processador com AVX2, placa de vídeo com Vulkan 1.3 e cerca de 10 GB livres.

## Problemas conhecidos
- Testado em um único PC, com o disco europeu (BCES00609). Instalar a partir de ISO ou PKG ainda não foi testado nesta versão.
- A história não foi jogada do começo ao fim. Seis missões, do início à batalha final, foram abertas e jogadas por alguns segundos cada.
- Geração de quadros testada só em placa NVIDIA.

Achou um erro? Abra uma [issue](../../issues) e anexe a pasta `user\logs` em um zip.

## Código fonte
O código está todo aqui. O motor fica em `engine`, a parte do inFAMOUS 1 em `port`, `natives` e `titles`, a conversão em `tools`, e o launcher em `tools/inf1_launcher`.
O caminho para compilar tudo no seu PC é o do projeto original: `Setup.cmd -FromSource` (veja [docs/README-SamiEnazi.md](docs/README-SamiEnazi.md)). Ele não foi testado de novo nesta versão.
O código da Beta 1 continua no [histórico](../../tree/1e5a89b).

## Créditos
- Base do port: [infamous-port](https://github.com/SamiEnazi/infamous-port), de SamiEnazi e colaboradores (MIT). O leia-me original está em [docs/README-SamiEnazi.md](docs/README-SamiEnazi.md).
- Motor: ps3recomp, de Ned Heller / sp00nznet e colaboradores (MIT)
- Beta 2 (launcher, menu, geração de quadros, português): Matheus Walysson
- NVIDIA DLSS e AMD FidelityFX, cada um com a sua licença, incluída no pacote

Projeto de fã, sem ligação com a Sony ou a Sucker Punch. O nome e o logotipo inFAMOUS são dos seus donos.

## English
Native PC port of the first inFAMOUS (PS3), no emulator, by Matheus Walysson, based on [SamiEnazi's infamous-port](https://github.com/SamiEnazi/infamous-port) (MIT). **The game is not included**: you need your own PS3 copy.
New in Beta 2: SamiEnazi's faster base, the Beta 1 launcher and F2 menu on top of it, optional AMD FSR 3 frame generation, and automatic updates from this page (checked by SHA-256; can be turned off in the launcher).
Open "inFamous 1 Beta 2 Setup.exe", choose your copy, click Install. Tested on one PC only, with the European disc.
