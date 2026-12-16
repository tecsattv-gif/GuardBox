# Teste: web rádio por Bluetooth no rádio do caminhão

Programa à parte, só para a **ESP32-WROOM-32D**. Baixa uma web rádio pelo hotspot do celular e manda o som por Bluetooth (A2DP) ao rádio do caminhão, como se fosse um telefone. Não faz parte das versões publicadas do GuardBox.

- **Rádio de fábrica:** Studio Souto Sertanejo Raiz. Só aceita endereços `http://` (esta ESP32 não tem memória para ligações seguras com o Bluetooth ligado).
- **Gravar:** `radio-caminhao-teste.bin` no endereço `0x0`. Apaga o programa da ponte (que se pode gravar de novo).
- **Configurar:** Wi-Fi `GuardBox-Radio`, senha `guardbox1`, página `http://192.168.4.1`. Para voltar à configuração: botão **BOOT** durante 3 s com a placa a funcionar.
- **Configurar pelo cabo (sem a página):** na consola a 115200, uma linha de cada vez: `rede NOME`, `senha SENHA`, `ligar`. Também `radio http://...`, `esquecer` (rádio do caminhão) e `estado`.
- **Emparelhar:** aparece como **GuardBox Radio**; PIN `0000` se o rádio pedir.
- **Bipes no rádio do caminhão:** 1 = sem Wi-Fi, 2 = a rádio não responde, 3 = falta memória para o formato do som.
- **Formatos:** MP3 precisa de ~42 kB livres; AAC/AAC+ de ~75 kB. O registo série (115200) mostra a memória livre e os cortes de 5 em 5 s.

**0.1.5:** memória para rádios AAC/AAC+: o Bluetooth só reserva as partes que usa (menos ~28 kB fixos) e a reserva da rádio é criada depois do descodificador. Testado em simulação com AAC-LC 64 kbps; falta confirmar na placa com AAC+. Continua só com `http://`.

**0.1.4:** o som cortava por falta de memória. O Bluetooth do ESP-IDF reservava 4112 bytes por pacote de som; com `patches/bt-a2dp-memoria.patch` (aplicar com `git apply` na pasta do ESP-IDF 5.5.4 antes de compilar) reserva só o tamanho do pacote. O som vai a 240 kbps em vez de 328, para deixar antena ao Wi-Fi. As definições passaram para `0x200000`: gravar o arquivo completo em `0x0` já não apaga o Wi-Fi nem o emparelhamento (ao passar para esta versão é preciso configurar uma última vez).

**0.1.3:** procura e liga ao rádio do caminhão. O Pioneer SPH-20DAB não procura aparelhos: espera que o telefone o escolha e pede **Y** para confirmar o código. A ESP32 liga sozinha ao Pioneer mais próximo; outro aparelho escolhe-se na consola com `bt NÚMERO`. Para atualizar sem perder o Wi-Fi guardado, gravar só o programa no endereço `0x10000`.

**0.1.2:** configuração pela consola, porque a página ainda dá "ligação reposta" na placa (causa por apurar; no simulador abre). A página regista agora cada ligação na consola.

**0.1.1:** a página de configuração dava "ligação reposta"; agora o Bluetooth fica desligado enquanto se configura e a página aceita pedidos maiores do navegador. O emparelhamento faz-se sempre pelo menu do rádio do caminhão.

Testado em simulação (QEMU) com MP3 128 kbps e AAC 64 kbps: só a parte da internet e do som. O Wi-Fi, o Bluetooth e a memória livre com os dois ligados só se confirmam na placa.
