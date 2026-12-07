-- 1.1.5: perfil da Comunidade com banner (parado ou GIF animado) e até 3 posts
-- em destaque. Só acrescenta: o Worker antigo continua funcionando com isto
-- aplicado, então a migração vem ANTES do deploy.
-- O banner usa o mesmo armazenamento das mídias dos posts (community_media.js);
-- `purpose` impede que um banner vire anexo de post (apps antigos não abrem GIF).
ALTER TABLE community_media ADD COLUMN purpose TEXT NOT NULL DEFAULT 'post'
  CHECK(purpose IN ('post', 'banner'));
ALTER TABLE community_profiles ADD COLUMN banner TEXT REFERENCES community_media(id) ON DELETE SET NULL;
-- A leitura pública da mídia confere de quem é o banner: sem índice, varreria os perfis.
CREATE UNIQUE INDEX community_profiles_banner ON community_profiles(banner) WHERE banner IS NOT NULL;

-- Post apagado (pelo autor, pela moderação ou junto com a conta) sai do destaque sozinho.
CREATE TABLE community_highlights (
  post TEXT PRIMARY KEY REFERENCES community_posts(id) ON DELETE CASCADE,
  uid TEXT NOT NULL REFERENCES community_profiles(uid) ON DELETE CASCADE,
  created_at INTEGER NOT NULL
);
CREATE INDEX community_highlights_owner ON community_highlights(uid, created_at DESC);
