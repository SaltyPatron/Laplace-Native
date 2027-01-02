/* The highway: the types as the resources list them, read back from the records by slot and by ID, and the edges. */
#include "laplace/laplace.h"
#include "laplace/highway.h"
#include "laplace/relation.h"
#include "check.h"
#include <string.h>

static void identifiers_check(const lp_highway *h,const lp_tier0_record *t0){
    lp_text *text=lp_text_new(t0); CHECK(text,"identifier decomposer"); if (!text) return;
    size_t active=0,retired=0;
    for (size_t li=0; li<h->nlists; li++) {
        const lp_list *list=h->list+li;
        for (uint32_t slot=0; slot<list->count; slot++) {
            const lp_tier0_record *record=lp_highway_at(h,list,slot);
            const char *identifier=lp_highway_identifier(h,list,slot);
            if (!record) { retired++; CHECK(!identifier,"retired slot has no fabricated identifier"); continue; }
            active++; CHECK(identifier && *identifier,"%s:%u contains its identifier",list->name,slot);
            if (!identifier) continue;
            const char *const *parts; size_t np=lp_highway_identifier_parts(h,list,slot,&parts);
            CHECK(np>0,"active identifier has components"); if (!np) continue;
            const char *const *indexed;
            size_t indexed_count=lp_highway_identifier_parts_for_id(h,&record->id,&indexed);
            CHECK(indexed_count==np,"ID lookup retains every canonical component");
            for(size_t i=0;i<np && i<indexed_count;i++)CHECK(!strcmp(indexed[i],parts[i]),"ID lookup preserves component order and bytes");
            lp_ref *children=malloc(np*sizeof *children); CHECK(children,"identifier components"); if (!children) continue;
            for (size_t i=0; i<np; i++) children[i]=lp_text_decompose(text,(const uint8_t *)parts[i],strlen(parts[i]),NULL,NULL);
            lp_ref value=np==1 ? children[0] : lp_ref_compose(children,np,lp_tier_above(children,np)); free(children);
            lp_ref resolved,immediate[4];size_t direct_count;
            CHECK(lp_highway_decompose(h,text,&record->id,NULL,NULL,&resolved,immediate,4,&direct_count)
                && lp_id_eq(&resolved.id,&value.id) && !memcmp(resolved.c.m,value.c.m,sizeof value.c.m)
                && resolved.tier==value.tier && direct_count>0,"mapped content resolves through the shared Native decomposer");
            CHECK(lp_id_eq(&record->id,&value.id) && !memcmp(record->m,value.c.m,sizeof record->m)
                && record->pad==value.tier && record->hilbert==lp_hilbert4(&value.c),"%s:%u is its canonical identifier composition %s",list->name,slot,identifier);
            CHECK((np>1 || lp_highway_key(h,list,identifier)==slot) && lp_highway_slot(h,list,&value.id)==slot,
                "%s:%u resolves by identifier and ID",list->name,slot);
        }
    }
    CHECK(active+retired==h->nrec,"every frozen slot is accounted for");
    const char *lists[]={"ili","pbroleset","vaframe","vnclass","upos","language"};
    const char *names[]={"i46360","abandon.01","va:0001f","leave-51.2","NOUN","eng"};
    for (size_t i=0; i<sizeof names/sizeof *names; i++)
        CHECK(lp_highway_key(h,lp_highway_list(h,lists[i]),names[i])>=0,"required identifier %s",names[i]);
    const char *fnlists[]={"fnframe","fnfe","fnlu"}, *fnkeys[]={"2031","12338","14839"};
    const char *fnnames[]={"Abandonment","Agent","abandon.v"};
    lp_ref frame=lp_text_decompose(text,(const uint8_t *)fnnames[0],strlen(fnnames[0]),NULL,NULL);
    for (size_t i=0; i<3; i++) {
        const lp_list *list=lp_highway_list(h,fnlists[i]); int64_t slot=lp_highway_key(h,list,fnkeys[i]);
        lp_ref wanted=frame;
        if (i) { lp_ref p[]={frame,lp_text_decompose(text,(const uint8_t *)fnnames[i],strlen(fnnames[i]),NULL,NULL)}; wanted=lp_ref_compose(p,2,lp_tier_above(p,2)); }
        const lp_tier0_record *record=slot<0 ? NULL : lp_highway_at(h,list,(uint32_t)slot);
        CHECK(record && lp_id_eq(&record->id,&wanted.id),"FrameNet numeric %s resolves to its named/composite identifier",fnkeys[i]);
    }
    const lp_list *ili=lp_highway_list(h,"ili"), *synsets=lp_highway_list(h,"Synset");
    int64_t dog=lp_highway_key(h,ili,"i46360"); const lp_edge *edges=NULL;
    size_t n=dog<0 ? 0 : lp_highway_edges(h,"ili",(uint32_t)dog,"Synset",&edges);
    CHECK(n && synsets,"ILI has real WN-LMF Synset crosswalks");
    for (size_t i=0; i<n; i++) {
        const lp_edge *back=NULL; size_t count=lp_highway_edges(h,"Synset",edges[i].to,"ili",&back); bool found=false;
        for (size_t j=0; j<count; j++) found|=back[j].to==(uint32_t)dog;
        CHECK(found,"Synset interchange is bidirectional");
    }
    lp_text_free(text);
    printf("highway identifiers: %zu canonical, %zu reserved\n",active,retired);
}

static void envelope_check(const lp_highway *h){
    const lp_list *upos=lp_highway_list(h,"upos"); if (!upos) return;
    lp_tier0_record records[2]={*lp_highway_at(h,upos,7),*lp_highway_at(h,upos,15)};
    records[0].rank=0; records[1].rank=1;
    const char layout[]="records\t2\nedges-count\t1\nlist\tpos\tPart of speech\t0\t2\nedges\tpos\tpos\t0\t1\n";
    const char keys[]="pos\tNOUN\t0\npos\tVERB\t1\n";
    const char ids[]={1,0,0,0,'N','O','U','N',0,1,0,0,0,'V','E','R','B',0};
    lp_edge edge={0,1}; const char *path="highway-envelope-valid.bin";
    CHECK(lp_highway_write(path,records,2,&edge,1,layout,sizeof layout-1,keys,sizeof keys-1,ids,sizeof ids),"write a complete envelope");
    const lp_highway *roundtrip=lp_highway_map(path);
    CHECK(roundtrip && lp_highway_key(roundtrip,lp_highway_list(roundtrip,"pos"),"VERB")==1,
        "a standalone file retains its keys and list metadata");
    if (roundtrip) { const lp_edge *out=NULL; CHECK(lp_highway_edges(roundtrip,"pos",0,"pos",&out)==1 && out->to==1,"standalone CSR edge"); }
    FILE *version=fopen(path,"rb"); char magic[8]={0};
    CHECK(version && fread(magic,1,sizeof magic,version)==sizeof magic && !memcmp(magic,"LPHW0002",8),
        "ordinary keys retain the existing envelope version");
    if (version) fclose(version);
    const char references[]="pos\tNOUN\t0\npos\tVERB\t1\nrelease-a\tsame-key\tpos\t0\nrelease-b\tsame-key\tpos\t1\n";
    const char *reference_path="highway-envelope-references.bin";
    CHECK(lp_highway_write(reference_path,records,2,&edge,1,layout,sizeof layout-1,references,sizeof references-1,ids,sizeof ids),
        "write source pointer namespaces in the same file");
    const lp_highway *referenced=lp_highway_map(reference_path);
    CHECK(referenced && referenced->nrec==2 && referenced->nlists==1,
        "pointer namespaces add neither records nor mask lists");
    const lp_tier0_record *a=lp_highway_resolve(referenced,"release-a","same-key"),
        *b=lp_highway_resolve(referenced,"release-b","same-key");
    CHECK(a && b && lp_id_eq(&a->id,&records[0].id) && lp_id_eq(&b->id,&records[1].id)
        && !memcmp(a->m,records[0].m,sizeof a->m) && !memcmp(b->m,records[1].m,sizeof b->m),
        "one key in two releases resolves to each release's existing canonical record");
    CHECK(!lp_highway_resolve(referenced,"release-c","same-key")
        && !lp_highway_resolve(referenced,"release-a","absent")
        && !lp_highway_resolve(referenced,NULL,"same-key")
        && !lp_highway_resolve(referenced,"release-a",NULL),"unresolved pointers remain unresolved");
    CHECK(referenced && lp_highway_key(referenced,lp_highway_list(referenced,"pos"),"VERB")==1,
        "ordinary list-slot lookup remains valid beside cross-list references");
    version=fopen(reference_path,"rb");
    CHECK(version && fread(magic,1,sizeof magic,version)==sizeof magic && !memcmp(magic,"LPHW0003",8),
        "extended keys select a new envelope that older readers reject");
    if (version) fclose(version);
    const char ambiguous[]="pos\tNOUN\t0\npos\tVERB\t1\nrelease\tmerged\tpos\t0\nrelease\tmerged\tpos\t1\nrelease\tmerged\tpos\t0\n";
    const char *ambiguous_path="highway-envelope-ambiguous.bin";
    CHECK(lp_highway_write(ambiguous_path,records,2,&edge,1,layout,sizeof layout-1,ambiguous,sizeof ambiguous-1,ids,sizeof ids),
        "write every target of a many-to-one source mapping");
    const lp_highway *multiple=lp_highway_map(ambiguous_path);
    CHECK(multiple && !lp_highway_resolve(multiple,"release","merged"),
        "a singular lookup cannot choose one of several canonical targets");
    uint32_t cursor=0; unsigned count=0,seen=0; const lp_tier0_record *target;
    while ((target=lp_highway_resolve_next(multiple,"release","merged",&cursor))) {
        count++;
        for (unsigned i=0; i<2; i++) if (lp_id_eq(&target->id,&records[i].id)) {
            seen|=1u<<i; CHECK(!memcmp(target->m,records[i].m,sizeof target->m),"candidate keeps its canonical coordinates");
        }
    }
    CHECK(count==2 && seen==3 && !lp_highway_resolve_next(multiple,"release","merged",&cursor),
        "enumeration retains both distinct targets exactly once and terminates");
    cursor=0;
    CHECK(lp_highway_resolve_next(referenced,"release-a","same-key",&cursor)==a
        && !lp_highway_resolve_next(referenced,"release-a","same-key",&cursor),"ordinary pointers enumerate once");
    cursor=0;
    CHECK(!lp_highway_resolve_next(multiple,"release","absent",&cursor)
        && !lp_highway_resolve_next(multiple,"release","merged",NULL),"empty and invalid enumeration is safe");
    remove(ambiguous_path);
    const char *bad_references[]={"release\tkey\tabsent\t0\n","release\tkey\tpos\t2\n",
        "pos\tkey\t0\npos\tkey\t1\n","\tkey\tpos\t0\n"};
    const char *bad_paths[]={"highway-reference-unknown-list.bin","highway-reference-past-list.bin",
        "highway-reference-conflict.bin","highway-reference-empty-namespace.bin"};
    for (size_t i=0; i<sizeof bad_paths/sizeof *bad_paths; i++) {
        CHECK(lp_highway_write(bad_paths[i],records,2,&edge,1,layout,sizeof layout-1,
            bad_references[i],strlen(bad_references[i]),ids,sizeof ids) && !lp_highway_map(bad_paths[i]),
            "invalid or conflicting reference %zu is rejected despite a valid checksum",i);
        remove(bad_paths[i]);
    }
    remove(reference_path);
    FILE *in=fopen(path,"rb"), *out=fopen("highway-envelope-corrupt.bin","wb");
    CHECK(in && out,"open corruption probe");
    if (in && out) { int c; size_t i=0; while ((c=fgetc(in))!=EOF) { if (i++==110) c^=1; fputc(c,out); } }
    if (in) fclose(in); if (out) fclose(out);
    CHECK(!lp_highway_map("highway-envelope-corrupt.bin"),"payload corruption fails checksum validation");
    edge.to=2;
    CHECK(lp_highway_write("highway-envelope-bad-edge.bin",records,2,&edge,1,layout,sizeof layout-1,keys,sizeof keys-1,ids,sizeof ids)
        && !lp_highway_map("highway-envelope-bad-edge.bin"),"a valid checksum cannot admit an out-of-range edge");
    edge.to=1; const char bad_keys[]="pos\tNOUN\t2\n";
    CHECK(lp_highway_write("highway-envelope-bad-key.bin",records,2,&edge,1,layout,sizeof layout-1,bad_keys,sizeof bad_keys-1,ids,sizeof ids)
        && !lp_highway_map("highway-envelope-bad-key.bin"),"out-of-range textual keys are rejected");
    char bad_ids[sizeof ids]; memcpy(bad_ids,ids,sizeof ids); bad_ids[0]=0;
    CHECK(lp_highway_write("highway-envelope-bad-identifier.bin",records,2,&edge,1,layout,sizeof layout-1,keys,sizeof keys-1,bad_ids,sizeof bad_ids)
        && !lp_highway_map("highway-envelope-bad-identifier.bin"),"a live slot cannot have an empty identifier even with a valid checksum");
    in=fopen(path,"rb"); out=fopen("highway-envelope-truncated.bin","wb");
    if (in && out) for (size_t i=0; i<100; i++) { int c=fgetc(in); if (c==EOF) break; fputc(c,out); }
    if (in) fclose(in); if (out) fclose(out);
    CHECK(!lp_highway_map("highway-envelope-truncated.bin"),"truncation fails before cache publication");
    remove("highway-envelope-corrupt.bin"); remove("highway-envelope-bad-edge.bin");
    remove("highway-envelope-bad-key.bin"); remove("highway-envelope-truncated.bin");
    remove("highway-envelope-bad-identifier.bin");
    remove(path); /* Windows removes mapped files after process exit. */
}

static void banks_check(const lp_highway *h, const lp_tier0_record *t0){
    char manifest[4096]; snprintf(manifest, sizeof manifest, "%s/banks.tsv", LAPLACE_MANIFEST);
    FILE *registry = fopen(manifest, "r"); CHECK(registry, "open the canonical bank manifest");
    if (registry) {
        char line[1024]; size_t count = 0;
        while (fgets(line, sizeof line, registry)) {
            if (line[0] == '#' || !strncmp(line, "bank\t", 5) || line[0] == '\n' || line[0] == '\r') continue;
            char name[32], list[32], group[16], carrier[16], encoding[8], extra; unsigned width, offset;
            int fields = sscanf(line, "%31s %31s %15s %15s %u %u %7s %c", name, list, group, carrier, &width, &offset, encoding, &extra);
            CHECK(fields == 7, "bank manifest row has seven fields"); if (fields != 7) continue;
            const lp_bank *bank = lp_highway_bank(h, name); count++;
            CHECK(bank && bank->list && !strcmp(bank->list->name, list) && !strcmp(bank->group, group)
                  && !strcmp(bank->carrier, carrier) && bank->width == width && bank->offset == offset
                  && bank->flags == !strcmp(encoding, "flags"), "%s artifact metadata matches the manifest", name);
        }
        CHECK(!ferror(registry) && count == h->nbanks, "artifact contains exactly the declared banks"); fclose(registry);
    }
    const char *required[] = { "kind", "upos", "lexfile", "deprel", "vnrole" };
    for (size_t i = 0; i < sizeof required / sizeof *required; i++)
        CHECK(lp_highway_bank(h, required[i]), "required carrier bank %s", required[i]);
    lp_text *text = lp_text_new(t0); CHECK(text, "canonical text decomposer");
    if (!text) return;
    lp_mask occupied = 0, base = 0;
    lp_mask256 occ256, base256;
    lp_mask256_zero(&occ256); lp_mask256_zero(&base256);
    for (size_t i = 0; i < h->nbanks; i++) {
        const lp_bank *bank = h->bank + i;
        uint32_t bw = lp_bank_word(bank);
        uint64_t bf = lp_bank_word_field(bank);
        CHECK(bw < LP_MASK256_WORDS && bf && !(occ256.w[bw] & bf), "%s has a disjoint field in 256 bits", bank->name);
        if (bw < LP_MASK256_WORDS) occ256.w[bw] |= bf;
        CHECK(bank->list && bank->list->count, "%s has frozen identifier slots", bank->name);
        if (bank->list && bank->list->count)
            CHECK(lp_mask256_put(&base256, bank, bank->list->count - 1), "pack256 %s's last slot", bank->name);
        if (bank->offset < LP_MASK_BITS) {
            lp_mask field = lp_mask_field(bank);
            CHECK(field && !(occupied & field), "%s has a disjoint field in 64 bits", bank->name); occupied |= field;
            if (bank->list && bank->list->count) CHECK(lp_mask_put(&base, bank, bank->list->count - 1), "pack %s's last slot", bank->name);
        }
    }
    for (size_t i = 0; i < h->nbanks; i++) {
        const lp_bank *bank = h->bank + i; if (!bank->list) continue;
        uint32_t bw = lp_bank_word(bank);
        uint64_t bf = lp_bank_word_field(bank);
        for (uint32_t slot = 0; slot < bank->list->count; slot++) {
            lp_mask256 v256 = base256;
            CHECK(lp_mask256_clear(&v256, bank) && lp_mask256_put(&v256, bank, slot)
                  && lp_mask256_get(&v256, bank) == slot && lp_mask256_has(&v256, bank, slot), "%s slot %u round trip (256)", bank->name, slot);
            CHECK(bw < LP_MASK256_WORDS && (v256.w[bw] & ~bf) == (base256.w[bw] & ~bf), "%s slot %u leaves other banks in word unchanged", bank->name, slot);
            const lp_tier0_record *record = lp_highway_at(h, bank->list, slot);
            lp_mask256 id256; lp_mask256_zero(&id256);
            CHECK(record && lp_mask256_add_id(h, &id256, &record->id) && lp_mask256_has(&id256, bank, slot), "%s slot %u resolved by its content ID (256)", bank->name, slot);
            if (bank->offset < LP_MASK_BITS) {
                lp_mask field = lp_mask_field(bank);
                lp_mask value = base;
                CHECK(lp_mask_clear(&value, bank) && lp_mask_put(&value, bank, slot)
                      && lp_mask_get(value, bank) == slot && lp_mask_has(value, bank, slot), "%s slot %u round trip", bank->name, slot);
                CHECK((value & ~field) == (base & ~field), "%s slot %u leaves every other bank unchanged", bank->name, slot);
                lp_mask identity = 0;
                CHECK(record && lp_mask_add_id(h, &identity, &record->id) && lp_mask_has(identity, bank, slot), "%s slot %u resolved by its content ID", bank->name, slot);
            }
        }
        lp_mask256 unch256 = base256;
        CHECK(!lp_mask256_put(&unch256, bank, bank->list->count) && !memcmp(&unch256, &base256, sizeof base256), "%s rejects out-of-range slots (256)", bank->name);
        lp_mask256 z256 = base256; CHECK(lp_mask256_clear(&z256, bank) && lp_mask256_get(&z256, bank) == -1, "%s has an unambiguous absent value (256)", bank->name);
        if (bank->offset < LP_MASK_BITS) {
            lp_mask unchanged = base;
            CHECK(!lp_mask_put(&unchanged, bank, bank->list->count) && unchanged == base, "%s rejects out-of-range slots without mutation", bank->name);
            lp_mask zero = base; CHECK(lp_mask_clear(&zero, bank) && lp_mask_get(zero, bank) == -1, "%s has an unambiguous absent value", bank->name);
        }

        char path[4096]; snprintf(path, sizeof path, "%s/slots/%s.tsv", LAPLACE_MANIFEST, bank->list->name);
        FILE *f = fopen(path, "r"); CHECK(f, "open frozen registry %s", path); if (!f) continue;
        char line[2048]; uint32_t seen = 0;
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#' || !strncmp(line, "slot\t", 5)) continue;
            char *s = strtok(line, "\t\r\n"), *hex = strtok(NULL, "\t\r\n");
            char *status = strtok(NULL, "\t\r\n"), *key = strtok(NULL, "\t\r\n");
            CHECK(s && hex && status && key, "%s registry row has slot, ID, status, key", bank->name);
            if (!s || !hex || !status || !key) continue;
            uint32_t slot = (uint32_t)strtoul(s, NULL, 10); lp_id expected, frozen;
            CHECK(slot == seen++, "%s slots stay contiguous and frozen", bank->name);
            const lp_tier0_record *record = lp_highway_at(h, bank->list, slot);
            bool valid = strlen(hex) == 32 && lp_id_unhex(hex, &frozen) && lp_text_id(text, key, strlen(key), &expected);
            CHECK(valid && record && lp_id_eq(&expected, &frozen) && lp_id_eq(&expected, &record->id),
                  "%s slot %u is the canonical composition of %s", bank->name, slot, key);
            lp_ref composed = lp_text_decompose(text, (const uint8_t *)key, strlen(key), NULL, NULL);
            CHECK(record && !memcmp(record->m, composed.c.m, sizeof composed.c.m), "%s slot %u has the canonical centroid", bank->name, slot);
        }
        CHECK(!ferror(f) && seen == bank->list->count, "%s registry covers every slot", bank->name); fclose(f);
    }
    lp_mask merged = UINT64_C(0xaaaaaaaaaaaaaaaa), before = merged;
    CHECK(lp_mask_merge(h, base, base, &merged) && merged == base, "merging identical carriers is idempotent");
    const lp_bank *upos = lp_highway_bank(h, "upos"), *kind = lp_highway_bank(h, "kind"), *lexfile = lp_highway_bank(h, "lexfile");
    if (upos && kind && lexfile) {
        lp_mask a = 0, b = 0; lp_mask_put(&a, upos, 7); lp_mask_put(&b, upos, 15);
        CHECK(lp_mask_merge(h, a, b, &merged) && lp_mask_has(merged, upos, 7)
              && lp_mask_has(merged, upos, 15) && lp_mask_get(merged, upos) == -2, "upos flags union polysemous NOUN|VERB without conflict");
        const lp_tier0_record *verb = lp_highway_at(h, upos->list, 15);
        CHECK(verb && lp_mask_add_id(h, &a, &verb->id) && lp_mask_has(a, upos, 7) && lp_mask_has(a, upos, 15),
              "adding a second upos identifier sets both flags");
        a = b = 0; lp_mask_put(&a, lexfile, 0); lp_mask_put(&b, lexfile, 1);
        merged = before; CHECK(!lp_mask_merge(h, a, b, &merged) && merged == before, "conflicting enum values cannot be ORed into a third value");
        const lp_tier0_record *other = lp_highway_at(h, lexfile->list, 1); lp_mask original = a;
        CHECK(other && !lp_mask_add_id(h, &a, &other->id) && a == original, "adding a conflicting identifier preserves the original enum");
        a = b = 0; lp_mask_put(&a, kind, LP_KIND_CLAIM); lp_mask_put(&b, kind, LP_KIND_RECORD);
        CHECK(lp_mask_merge(h, a, b, &merged) && lp_mask_has(merged, kind, LP_KIND_CLAIM)
              && lp_mask_has(merged, kind, LP_KIND_RECORD) && lp_mask_get(merged, kind) == -2, "row roles union without losing either flag");
        /* Carrier-typed mask algebra (Laplace-Native#56): reject cross-carrier & occurrence bits on row masks. */
        const lp_bank *deprel_bank = lp_highway_bank(h, "deprel");
        const lp_bank *chess_game = lp_highway_bank(h, "chess_game");
        const lp_bank *math_domain = lp_highway_bank(h, "math_domain");
        CHECK(lp_bank_carrier(kind) == LP_CARRIER_ROW && lp_bank_carrier(upos) == LP_CARRIER_ENTITY &&
              (!deprel_bank || lp_bank_carrier(deprel_bank) == LP_CARRIER_OCCURRENCE) &&
              (!chess_game || lp_bank_carrier(chess_game) == LP_CARRIER_PHYSICALITY) &&
              (!math_domain || lp_bank_carrier(math_domain) == LP_CARRIER_PHYSICALITY),
              "lp_bank_carrier classifies row, entity, occurrence, and physicality banks accurately");
        lp_mask ent = 0, occ_bits = 0;
        CHECK(lp_mask_put_carrier(&ent, upos, 7, LP_CARRIER_ENTITY | LP_CARRIER_ROW) &&
              lp_mask_put_carrier(&ent, kind, LP_KIND_CLAIM, LP_CARRIER_ENTITY | LP_CARRIER_ROW),
              "entity carrier accepts entity + row banks");
        if (deprel_bank) {
            CHECK(!lp_mask_put_carrier(&ent, deprel_bank, 0, LP_CARRIER_ENTITY | LP_CARRIER_ROW),
                  "entity carrier rejects occurrence bank writes");
            lp_mask_put(&occ_bits, deprel_bank, 0);
            merged = before;
            CHECK(!lp_mask_merge_carrier(h, LP_CARRIER_ENTITY | LP_CARRIER_ROW, ent, occ_bits, &merged) && merged == before,
                  "entity carrier merge rejects occurrence bits");
        }
        lp_mask256 p256, p256_b, p256_out, p256_ent;
        lp_mask256_zero(&p256); lp_mask256_zero(&p256_b); lp_mask256_zero(&p256_out); lp_mask256_zero(&p256_ent);
        CHECK(lp_mask256_put_carrier(&p256, kind, LP_KIND_CLAIM, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW) &&
              !lp_mask256_put_carrier(&p256, upos, 7, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW),
              "physicality carrier accepts row kind and rejects entity upos");
        if (chess_game && math_domain) {
            CHECK(lp_mask256_put_carrier(&p256, chess_game, 0, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW) &&
                  lp_mask256_put_carrier(&p256_b, math_domain, 0, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW) &&
                  lp_mask256_merge_carrier(h, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW, &p256, &p256_b, &p256_out) &&
                  lp_mask256_has(&p256_out, chess_game, 0) && lp_mask256_has(&p256_out, math_domain, 0),
                  "physicality carrier merges high-word chess + math banks cleanly");
            lp_mask256 b_or, b_and, b_diff;
            lp_mask256_or(&p256, &p256_b, &b_or);
            lp_mask256_and(&b_or, &p256_b, &b_and);
            lp_mask256_andnot(&b_or, &p256_b, &b_diff);
            CHECK(lp_mask256_popcount(&p256) == 2 && lp_mask256_popcount(&p256_b) == 1 &&
                  lp_mask256_popcount(&b_or) == 3 && lp_mask256_popcount(&b_and) == 1 &&
                  lp_mask256_popcount(&b_diff) == 2 &&
                  lp_mask256_contains_all(&b_or, &p256) && lp_mask256_contains_all(&b_or, &p256_b) &&
                  !lp_mask256_contains_all(&p256, &p256_b) &&
                  lp_mask256_intersects(&b_or, &p256_b) && !lp_mask256_intersects(&p256, &p256_b),
                  "lp_mask256 bitwise helpers (and/or/andnot/intersects/contains_all/popcount) work across words 0..3");
        }
        lp_mask256_put(&p256_ent, upos, 7);
        CHECK(!lp_mask256_merge_carrier(h, LP_CARRIER_PHYSICALITY | LP_CARRIER_ROW, &p256, &p256_ent, &p256_out),
              "physicality carrier merge rejects entity upos bits");
    }
    if (occupied != UINT64_MAX) {
        lp_mask unknown = ~occupied & (UINT64_C(0) - ~occupied);
        merged = before; CHECK(!lp_mask_merge(h, base, unknown, &merged) && merged == before, "reserved carrier bits are rejected");
    }
    lp_list edge_list = { .count = 64 }; lp_bank edge = { .width = 64, .list = &edge_list, .flags = true };
    lp_mask boundary = 0; CHECK(lp_mask_put(&boundary, &edge, 63) && boundary == (UINT64_C(1) << 63)
                              && lp_mask_get(boundary, &edge) == 63, "bit 63 has no undefined shift");
    edge.offset = 1; CHECK(!lp_mask_field(&edge) && !lp_mask_put(&boundary, &edge, 0), "overflowing field is rejected");
    CHECK(!lp_mask_field(NULL) && !lp_mask_put(NULL, upos, 0), "missing mask descriptors are rejected");
    lp_text_free(text);
}

/* The universal part of speech a tagset's key reaches by its crosswalk edge; -1 for no edge, -2 for no such key. */
static int64_t crosswalk(const lp_highway *h, const char *tagset, const char *key){
    const lp_list *list = lp_highway_list(h, tagset); int64_t slot = list ? lp_highway_key(h, list, key) : -1;
    if (slot < 0) return -2;
    const lp_edge *e; size_t n = lp_highway_edges(h, tagset, (uint32_t)slot, "upos", &e);
    return n == 1 ? (int64_t)e[0].to : n ? -3 : -1;
}
/* Part-of-speech tagsets: highway lists in the core profile, each tag's crosswalk an edge to its upos slot. */
static void tagsets_check(const lp_highway *h, const lp_list *upos){
    static const struct { const char *name; uint32_t count, linked; } tagsets[] = {
        {"brown", 472, 472}, {"ptb", 68, 68}, {"wordnet-pos", 10, 5}, {"webster-pos", 30, 18}};
    CHECK(h && upos, "the tagsets' highway and its upos list");
    if (!h || !upos) return;
    for (size_t i = 0; i < sizeof tagsets / sizeof *tagsets; i++) {
        const lp_list *list = lp_highway_list(h, tagsets[i].name);
        CHECK(list && list->count == tagsets[i].count, "%s: %u tags", tagsets[i].name, list ? list->count : 0);
        if (!list) continue;
        uint32_t linked = 0;
        for (uint32_t slot = 0; slot < list->count; slot++) {
            const lp_edge *e; size_t n = lp_highway_edges(h, tagsets[i].name, slot, "upos", &e);
            CHECK(n <= 1 && (!n || e[0].to < upos->count), "%s slot %u: at most one edge, inside upos", tagsets[i].name, slot);
            linked += n == 1;
            const char *identifier = lp_highway_identifier(h, list, slot);
            CHECK(identifier && lp_highway_key(h, list, identifier) == (int64_t)slot, "%s slot %u resolves by its own identifier", tagsets[i].name, slot);
        }
        CHECK(linked == tagsets[i].linked, "%s: %u tags with a universal part of speech", tagsets[i].name, linked);
    }
    /* NLTK's universal tags carried to UD's: '.' is PUNCT, PRT is PART, CONJ is CCONJ, X stays X. */
    CHECK(crosswalk(h, "brown", "nn-tl") == 7 && crosswalk(h, "brown", "NN-TL") == 7, "Brown nn-tl, as the corpus or the tagset writes it, is NOUN");
    CHECK(crosswalk(h, "brown", ".") == 12 && crosswalk(h, "brown", "rp") == 9 && crosswalk(h, "brown", "cc") == 4
          && crosswalk(h, "brown", "fw-nn") == 16, "Brown's universal ., PRT, CONJ and X reach PUNCT, PART, CCONJ and X");
    const lp_list *brown = lp_highway_list(h, "brown");
    const char *title = brown ? lp_highway_identifier(h, brown, (uint32_t)lp_highway_key(h, brown, "nn-tl")) : NULL;
    CHECK(title && !strcmp(title, "NN-TL"), "a Brown tag's identifier is the tagset's capitals");
    CHECK(crosswalk(h, "ptb", "-LRB-") == 12 && crosswalk(h, "ptb", "PRP$") == 10 && crosswalk(h, "ptb", "CC") == 4
          && crosswalk(h, "ptb", "MD") == 15, "Penn Treebank tags reach PUNCT, PRON, CCONJ and VERB");
    CHECK(crosswalk(h, "wordnet-pos", "s") == 0 && crosswalk(h, "wordnet-pos", "r") == 2 && crosswalk(h, "wordnet-pos", "t") == -1,
          "WordNet's satellite is ADJ, r is ADV, and a phrase is its own category");
    CHECK(crosswalk(h, "webster-pos", "v. t.") == 15 && crosswalk(h, "webster-pos", "p. p.") == -1 && crosswalk(h, "webster-pos", "zz") == -2,
          "Webster's v. t. is VERB, its past participle its own category, an unknown abbreviation no key");
    const lp_edge *e; CHECK(lp_highway_edges(h, "upos", 7, "brown", &e) == 52, "the crosswalk reads both ways: 52 Brown tags are NOUN");
    const lp_tier0_record *nn = brown ? lp_highway_at(h, brown, (uint32_t)lp_highway_key(h, brown, "nn")) : NULL;
    CHECK(nn && !lp_highway_bank(h, "brown") && !lp_highway_bank(h, "ptb") && !lp_highway_bank_of(h, &nn->id, NULL),
          "a tagset is a list, never a bank: NN filters nothing itself");
}

int main(void){
    const lp_tier0_record *t0 = lp_tier0_map(LAPLACE_TIER0);
    CHECK(t0, "map the complete Tier-0 scalar cache");
    const lp_highway *h = lp_highway_map(NULL);
    CHECK(h != NULL, "cannot map the highway at %s (generate it with: laplace highway)", lp_highway_path());
    if (!h || !t0) DONE("highway");
    const lp_list *upos = lp_highway_list(h, "upos"), *deprel = lp_highway_list(h, "Universal dependency relation"), *ili = lp_highway_list(h, "ili");
    CHECK(upos && upos->count == 17, "UD's parts of speech: %u", upos ? upos->count : 0);
    CHECK(deprel && deprel->count >= 37, "UD's relations by the list's name as it is said");
    lp_id noun; lp_id_codepoints_utf8("NOUN", 4, &noun);
    int64_t s = lp_highway_slot(h, upos, &noun);
    CHECK(s == 7, "NOUN is UD's 8th part of speech: slot %lld", (long long)s);
    const lp_tier0_record *r = lp_highway_at(h, upos, 7);
    CHECK(r && !memcmp(&r->id, &noun, 16) && r->rank == 7, "the record of slot 7 is NOUN's content");
    CHECK(lp_highway_at(h, upos, 17) == NULL, "past the list's end");
    CHECK(lp_highway_slot(h, deprel, &noun) == -1, "NOUN is not a relation");
    CHECK(ili && ili->count > 100000, "CILI's concepts: %u", ili ? ili->count : 0);
    const lp_edge *e; size_t n = lp_highway_edges(h, "pbroleset", 0, "vnclass", &e);
    const lp_list *pb = lp_highway_list(h, "pbroleset"), *vn = lp_highway_list(h, "vnclass");
    CHECK(pb && vn, "PropBank's rolesets and VerbNet's classes are listed");
    size_t any = 0; for (uint32_t i = 0; pb && i < pb->count && !any; i++) any = lp_highway_edges(h, "pbroleset", i, "vnclass", &e);
    CHECK(any > 0, "some roleset maps to a class");
    if (any) { CHECK(e[0].to < vn->count, "an edge lands inside the list it names"); }
    (void)n;
    const lp_bank *kb = lp_highway_bank(h, "kind"), *ub = lp_highway_bank(h, "upos"), *db = lp_highway_bank(h, "deprel");
    static const char *const roles[] = { "claim", "record", "tuple", "file", "relation" };
    const uint32_t role_count = sizeof roles / sizeof *roles;
    CHECK(kb && kb->list && kb->list->count == role_count && kb->flags && !strcmp(kb->carrier, "row")
          && kb->width == 8 && kb->offset == 0, "kind: frozen row roles occupy the low flag byte");
    CHECK(LP_KIND_RELATION == 4, "Engine and PostgreSQL share the frozen relation slot");
    if (kb && kb->list) for (uint32_t slot = 0; slot < role_count; slot++) {
        lp_mask value = 0;
        const char *key = lp_highway_identifier(h, kb->list, slot);
        CHECK(key && !strcmp(key, roles[slot]), "kind slot %u names %s", slot, roles[slot]);
        CHECK(lp_mask_put(&value, kb, slot) && value == (UINT64_C(1) << slot)
              && lp_mask_has(value, kb, slot), "kind role %s retains its flag", roles[slot]);
    }
    CHECK(ub && ub->list == upos && ub->flags && ub->width == 17 && ub->offset == 8 && !strcmp(ub->group, "lexical") && !strcmp(ub->carrier, "entity"), "upos: 17-bit lexical flag bank on the entity");
    CHECK(db && !strcmp(db->group, "structural") && !strcmp(db->carrier, "occurrence"), "deprel: a structural bank on the occurrence");
    const lp_bank *fb = lp_highway_bank(h, "wnframe"); const lp_list *wnframe = lp_highway_list(h, "wnframe");     /* WordNet's verb frames: what a verb sense is used in */
    CHECK(fb && !strcmp(fb->group, "lexical") && !strcmp(fb->carrier, "entity") && fb->width == 6, "wnframe: a lexical enum field on the entity");
    CHECK(wnframe && fb && fb->list == wnframe && wnframe->count == 35, "WordNet's 35 identifier slots");
    int32_t bit; const lp_bank *nb = lp_highway_bank_of(h, &noun, &bit);
    CHECK(nb == ub && bit == 7, "NOUN is frozen slot 7 of the upos field");
    lp_id none; memset(&none, 0x5a, 16);
    CHECK(lp_highway_contains(h, &noun), "membership includes a listed identifier");
    CHECK(!lp_highway_contains(h, &none) && !lp_highway_contains(NULL, &noun)
          && !lp_highway_contains(h, NULL), "membership rejects absent IDs and mappings");
    CHECK(!lp_highway_find(h,&none) && !lp_highway_find(NULL,&noun) && !lp_highway_find(h,NULL),"record lookup rejects absent IDs and mappings");
    for (size_t i=0;i<h->nrec;i++) if (h->rec[i].pad!=LP_HIGHWAY_RETIRED) {
        const lp_tier0_record *record=lp_highway_find(h,&h->rec[i].id);
        CHECK(record && lp_id_eq(&record->id,&h->rec[i].id) && record->pad==h->rec[i].pad &&
              !memcmp(record->m,h->rec[i].m,sizeof record->m),"ID lookup preserves coordinates and tier at cache record %zu",i);
    }
    const lp_list *memberships[] = {upos, deprel, ili, pb, vn};
    for (size_t i = 0; i < sizeof memberships / sizeof *memberships; i++) {
        const lp_list *list = memberships[i];
        const lp_tier0_record *first = list ? lp_highway_at(h, list, 0) : NULL;
        CHECK(first && lp_highway_contains(h, &first->id), "membership spans every tested namespace %zu", i);
    }
    CHECK(lp_highway_bank_of(h, &none, &bit) == NULL && bit == -1, "no type, no bank");
    uint8_t fp[32]; lp_highway_fingerprint(h, fp); int zero = 1; for (int i = 0; i < 32; i++) zero &= fp[i] == 0;
    CHECK(!zero, "a fingerprint");
    banks_check(h, t0);
    identifiers_check(h,t0);
    envelope_check(h);
    const lp_highway *core_hw = lp_highway_map_branches(NULL, LP_HIGHWAY_BRANCH_CORE);
    CHECK(core_hw != NULL && lp_highway_active_branches(core_hw) == LP_HIGHWAY_BRANCH_CORE, "map core highway branch profile");
    CHECK(core_hw && lp_highway_list(core_hw, "upos") != NULL && lp_highway_list(core_hw, "ili") == NULL, "core highway branch filters non-core lists");
    tagsets_check(h, upos);
    tagsets_check(core_hw, core_hw ? lp_highway_list(core_hw, "upos") : NULL);
    DONE("highway");
}
