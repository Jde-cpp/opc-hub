# One root per (schema_name, slug) - ../mysql/access_resources_root.sql.
create unique index if not exists access_resources_root on access_resources( schema_name, slug ) where criteria is null;