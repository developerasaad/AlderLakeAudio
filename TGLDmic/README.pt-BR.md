# TGLDmic-Enhanced — Microfone interno do Acer Aspire 5 no Hackintosh

[Download v1.0.0](https://github.com/rodrigosalesf/TGLDmic-Enhanced/releases/tag/v1.0.0) | [English](README.md) | [Instalação detalhada](docs/INSTALL-ACER.md)

Solução para o microfone digital interno ausente ou sem áudio no **Acer Aspire 5 A515-57**, Intel Core i5-12450H (Alder Lake-H), codec Realtek ALC256, macOS Tahoe. O microfone está conectado ao DSP Intel Smart Sound Technology (SST), não diretamente ao codec HDA. A kext inicializa o firmware Intel SOF e o plug-in HAL apresenta o microfone ao CoreAudio.

| Configuração validada | Valor |
|---|---|
| Notebook | Acer Aspire 5 A515-57 |
| CPU | i5-12450H |
| Controlador Intel SST | 8086:51C8 / 1025:1616 |
| Codec | Realtek ALC256 (10EC:0256) |
| Áudio HDA | AppleALC 1.9.9 layout-id 56 + SimpleHDA 1.0.2 |
| Sistema | macOS Tahoe 26.7.3 (25G342), OpenCore |
| Microfone | Estéreo, 48 kHz, 2 canais |
| Versão final | Kext 0.5.2 + HAL 0.5.3 |

## Funcionalidades comprovadas
Microfone integrado, gravação e reprodução de voz, áudio limpo na avaliação do usuário, volume, mute, Siri manual, Ditado e alto-falantes. Inicialização sob demanda do DSP, sessões consecutivas e desligamento após captura.

## Instalação
Baixe e extraia o pacote da release. Faça backup da EFI e use um pendrive de teste. Adicione TGLDmic.kext em EFI/OC/Kexts e registre em Kernel > Add após AppleALC. Preserve os demais boot-args e acrescente `-tgldmicadlsvc` (remova os argumentos de diagnóstico conflitantes). Reinicie, aguarde 30 segundos e execute `bash install.sh` dentro da pasta extraída. Selecione **Internal Microphone (TGLDmic)** em Ajustes > Som > Entrada. Para remover, use `bash uninstall.sh` e volte à EFI original.

## Limitações
P2 com chiado/não funcional na RC2 não foi corrigido. A opção “E aí, Siri” não estava disponível no Hackintosh; Siri manual funciona. Suspensão, gravações prolongadas, outros modelos e outras versões do macOS não foram validados. O perfil Alder Lake exige PCI e subsystem exatos; ALC256 isoladamente não garante compatibilidade. Driver de kernel experimental quanto à propriedade compartilhada dos streams HDA: mantenha backup e não descarregue a kext durante o uso. Não é necessário reduzir proteções adicionais do macOS na configuração validada.

## Créditos
Desenvolvimento Enhanced por rodrigosalesf; projeto original labrouss/TGLDmic, Sound Open Firmware, Intel, Linux SOF, Acidanthera, LatSOFAudio e acp6x-pdm-macos. Licença BSD-3-Clause original preservada, firmware Intel com licença separada. Projeto comunitário independente.

Palavras-chave: Acer Aspire 5 Hackintosh microfone interno, Acer A515-57 ALC256, Intel SST DMIC macOS Tahoe, AppleALC layout 56, microfone sem som, OpenCore Alder Lake, Siri Ditado.
