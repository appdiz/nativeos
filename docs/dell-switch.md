# Dell compartilhado por Wi-Fi

O cliente usa dois repositórios irmãos. A troca remota exige um ProjectOS com suporte ao protocolo de recuperação e o menu pareado instalado. O código do ProjectOS e os dados privados de pareamento ficam fora deste repositório.

## Cadastrar a rede do OptiPlex pelo Windows

Com o pendrive no Dell pareado, o ProjectOS online e o ciclo autorizado, execute na raiz do OptiPlex

```powershell
python dell.py wifi-key
python dell.py wifi
```

O primeiro comando usa um boot de diagnóstico para obter uma chave pública de uso único. O cliente confere a assinatura do Dell e o identificador da tentativa. O Dell só oferece a chave se o TPM estiver disponível e o arquivo de perfil estiver ausente.

No segundo comando, o proprietário preenche a janela local. Não peça dados de acesso no chat, na linha de comando ou em arquivos. Use WPA2-Personal com SSID de 1 a 32 caracteres ASCII imprimíveis, senha de 8 a 63 e uma senha mestra diferente de 12 a 63. O cliente deriva as chaves localmente. Trate o pacote cifrado como material sensível. No Dell, somente uma tentativa assinada pode consumir o identificador de uso único.

O Native tenta obter um IP antes de agendar a gravação do perfil cifrado. Os dois testes seguintes usam a imagem original. Para cada um, exija `prof=A`, `ip=1`, `native_ssh=true` e `diagnostic_returned`. O último retorno deixa o ProjectOS ativo. A troca permanente é uma operação distinta. Se a primeira tentativa falhar, verifique o diagnóstico antes de solicitar outra chave. Um perfil já presente é preservado.

## Diagnóstico sem intervenção

Com o Dell no ProjectOS e o pendrive conectado nele, execute `python dell.py diagnose` em qualquer um dos projetos. É um ciclo de teste autorizado com reinícios. Mantenha o menu, a rede e o teclado intocados. O agente usa a imagem local de depuração e o banco inativo. Mesmo com rede disponível, o monitor não promove a imagem nem confirma a troca. Ao expirar o prazo de 180 s, o Native solicita o reinício para o ProjectOS.

O ProjectOS geração 8 lê e remove a variável de diagnóstico `DellRadio` de 192 bytes. O Native tenta escrevê-la uma vez ao expirar a tentativa, sem senhas, SSIDs ou conteúdo digitado. Se ela faltar, o ProjectOS consulta o arquivo no pendrive. O monitor só aceita `diagnostic_returned` com o CRC esperado, o identificador da tentativa e uma nova resposta autenticada do ProjectOS. Esse resultado comprova a coleta e o retorno. Confira o campo `last_native` para avaliar o rádio.

| Campo | Leitura |
|---|---|
| `ps2` | Inicialização do controlador e resposta do auxiliar. Não comprova eventos físicos. |
| `aps`, `ip` | Redes observadas e presença de endereço IPv4. |
| `ws`, `fw` | Workspace disponível e firmware QuZ pré-carregado pela UEFI. O driver confere o SHA-256 antes de usá-lo. |
| `usb` | Primeiro dispositivo de armazenamento. Pronto, gravável, proteção, cache e último código SCSI. |
| `status` | Último estado do driver. |

Se aparecer apenas `source_online`, preserve o banco ativo e examine o log. O registro pode ter vindo de uma tentativa anterior. Evite repetição sem limite. Um travamento completo impede o temporizador de software e a coleta.

### Persistência pela UEFI e leitura do diagnóstico

O OptiPlex usa a UEFI no início do boot para gravar no FAT32 pareado. O driver USB continua respeitando a proteção contra gravação quando o dispositivo não confirma a sincronização do cache. Alterações feitas no Native ficam pendentes até iniciar novamente uma imagem compatível do OptiPlex no mesmo computador e pendrive. O ProjectOS não aplica as preferências.

- `Settings > Mouse` e `Settings > Keyboard` aceitam cliques ou setas. Use Page Up e Page Down para navegar entre seções e Enter para aplicar a linha selecionada. Os ajustes de entrada têm dois arquivos alternados em `workspace`. A fila UEFI guarda apenas a última seleção.
- `save=1` indica criação e releitura de `lab-probe.bin`. O valor 2 indica que o registro anterior passou na validação e o novo foi gravado e relido. O valor 3 confirma que o registro da mesma imagem sobreviveu ao reinício. O valor 0 não comprova persistência.
- `prof=N` indica ausência de `workspace/wifi.wpf`, E indica erro de leitura, I indica formato ou tamanho inválido, P indica cabeçalho presente, L indica falha de abertura ou desbloqueio, F indica que a tentativa de conexão não iniciou e A indica tentativa aceita. A autenticação do agente exige ainda `native_ssh=true`. Verifique também o IP e o estado do rádio.
- `ev` conta pressões de teclas e movimentos PS/2 desde a inicialização. O relatório não contém os valores das teclas. A ausência de eventos com o computador parado não prova falha de hardware.
- Se o arquivo de perfil não existir, a descoberta de redes ainda funciona. O Native só enfileira um novo perfil cifrado após uma conexão bem-sucedida com a opção de salvar. Não substitui um perfil existente nem reutiliza o do ProjectOS.

## Recuperação pelo ProjectOS

Use ProjectOS geração 8 com o pendrive pareado no Dell. O comando de recuperação exige um perfil Wi-Fi do OptiPlex que conecte sozinho. Para o primeiro cadastro, siga as instruções no início deste guia.

1. Compile com `bash build.sh --dell-debug` em `source/native`. Confira o SHA-256 com `python dell.py status` na raiz do OptiPlex. Em outra janela, `python dell.py trace --seconds 900` acompanha os eventos. Entradas com `history=true` são antigas.
2. Execute `python dell.py rescue`. A primeira tentativa usa o banco inativo. O monitor verifica por SSH a sessão, o identificador, o CRC, a imagem e a assinatura. O comando `dell L` registra em `LabLive` o marcador anterior, o candidato e o identificador aleatório da próxima tentativa. A preferência de boot continua no ProjectOS. Aguarde o retorno automático após o prazo de 180 s.
3. Após receber o diagnóstico correspondente com IP e confirmar o retorno, o cliente reenvia a mesma imagem assinada. Na segunda tentativa a UEFI verifica a mídia, o identificador e os dois marcadores antes de consumir a autorização. Grava, sincroniza e relê `Live.bin`. Se falhar, tenta restaurar o marcador anterior. Uma interrupção de energia durante a escrita pode exigir reparo local.
4. O monitor relê a imagem, a assinatura e `Live.bin` por SFTP antes de confirmar a escolha do sistema por SSH. Aguarde `confirmed`. Em caso de retorno, confira o novo número de boot do ProjectOS e procure `LAST_NATIVE` com o CRC da imagem testada. Um registro `UEFI entry` indica apenas que o código EFI iniciou. O Native tenta atualizar o arquivo com o estado dos controladores, contagem de redes e presença de IP.
5. A janela de 180 s começa na saída do menu. A transferência, o firmware e a reconexão do ProjectOS aumentam a duração total. Sem conexão do Native, a telemetria só chega após o retorno do ProjectOS e requer que o arquivo tenha sido gravado e lido. Um travamento que impeça a execução do temporizador exige recuperação local.

## Uso pelo agente

Após a migração, execute na raiz de qualquer dos dois projetos.

```powershell
python dell.py status
python dell.py switch optiplex
python dell.py switch projectos
```

Execute uma troca por vez. O agente inicia ou renova os monitores gerenciados e verifica a presença de ambos. O monitor do OptiPlex usa SSH com a chave de host pareada e o do ProjectOS usa o canal de atualização autenticado. Os monitores compartilham somente uma solicitação local com prazo e eventos por identificador. Um monitor sem contato com o kernel não comprova disponibilidade.

O cliente exige uma resposta recente. O ProjectOS responde ao desafio PRB1 com ECO1 e recebe SWO1 para solicitar o OptiPlex. Na volta, o OptiPlex recebe o pedido por SSH. O menu identifica o pareamento, lê DellNext e consome o pedido antes de iniciar o destino. DellBoot é volátil e carrega o identificador de 128 bits e o instante inicial. O sistema em teste tem 180 segundos para confirmar. No ProjectOS, TRY1, CMT1 e DON1 passam pelo canal assinado. No OptiPlex a confirmação por SSH exige o identificador publicado em board.

A confirmação grava e relê DellNext na NVRAM do Dell. No boot seguinte o menu atualiza Choice.bin e verifica o resultado. Uma troca inversa imediata leva também a escolha já confirmada. Se o USB for removido antes desse boot, o status local de Choice.bin ainda pode indicar o sistema anterior. Select continua sendo uma operação local.

O prazo do cliente inclui o tempo de reinicialização e a redescoberta da máquina. O prazo de 180 s pertence ao destino. Em falha de carga o menu tenta a origem diretamente. Em perda de rede o kernel solicita reinício quando o prazo expira. O monitor só registra rollback_confirmed se observou a tentativa no destino e autenticou a origem novamente. Se não há resposta, o resultado é unknown.

## Validação

Execute `python -B -m unittest discover -s client` no Windows. No Linux, use `source/native/check.sh` e as verificações de mídia em `source/menu/check-update.sh` e `source/native/check-wifi-usb.sh`. O teste de mídia usa um disco virtual descartável. Os testes de integração com ProjectOS exigem a pasta irmã.

O suporte MediaTek é experimental. A validação de firmware e a inicialização do dispositivo não comprovam uma sessão WPA2.

## Migração supervisionada

1. Com autorização para a migração física, conferir pareamento, hash do menu atual, Choice.bin, bancos e imagens ativas. Fazer backup integral da mídia e dos hashes locais. Não formatar. Não substituir ProjectOS.efi. Não transferir credenciais entre sistemas.
2. Preparar no Windows com `python client/stage_dual.py` na raiz do OptiPlex. A ferramenta lê o menu atual, confere o hash e a chave pública e grava somente em Wireless/migration no PC. Verificar previous.efi e candidate.efi com os respectivos hashes. Nunca instalar diretamente o modelo de build.
3. Atualizar os kernels pelos fluxos independentes e conferir os hashes e o banco confirmado em cada sistema. Em janela supervisionada, instalar o menu personalizado com cópia de segurança do anterior, conferir a leitura da mídia e atualizar Wireless/loader.sha256 pelo hash personalizado. Para desfazer a migração, restaurar previous.efi e o hash anterior. A mudança de PCR pode exigir senha mestra e regravação local do perfil.
4. No Dell sem cabo, confirmar os dois acessos locais, reconexão, identificação do host, acesso a variáveis UEFI após ExitBootServices e registro de reset ACPI. Testar ambos os sentidos, repetir cada boot, interromper a confirmação por 180 s e registrar o tempo de retorno com um novo desafio. Verificar separadamente falha de carga e travamento completo com recuperação local disponível.
5. O temporizador de software requer execução do kernel. A disponibilidade de watchdog independente no Dell continua em aberto. Em travamento completo pode ser necessário reiniciar manualmente. As teclas 1 e 2 permanecem disponíveis.
