#pragma once

// Associação de arquivos de vídeo com o Video Player (por usuário, HKCU).
//
// O Windows 11 não permite um app se tornar o padrão sozinho: registramos o
// app como candidato e o usuário confirma em Configurações > Aplicativos
// padrão (é a proteção anti-sequestro do sistema).

namespace assoc {

// Registra o app para abrir vídeos: ProgID, entrada em "Abrir com" e
// Capabilities (para aparecer na página de Aplicativos padrão).
void Register();

// Abre a página de Aplicativos padrão do Windows já focada no Video Player.
void OpenDefaultApps();

}  // namespace assoc
