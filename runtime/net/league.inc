/* Included by lobby.c to share its controller and software renderer. */
typedef struct {
    char name[19];
    int rank, rating, flags;
} LeaguePlayer;

static struct {
    char key[65], path[1200], name[19], season[13], badge[26], state[16], host[19], guest[19], last[16];
    char error[96];
    int rating, wins, losses, draws, code, submitted, delta, count;
    unsigned room_poll;
    unsigned long long id;
    LeaguePlayer players[64];
} league;

static int league_api(const char *action) {
    char request[129], reply[4097], token[65];
    snprintf(request, sizeof(request), "%s %s", *league.key ? league.key : "-", action);
    if (!sc2_league_request(frontend_online, request, reply)) {
        strcpy(league.error, "LEAGUE UNAVAILABLE - CHECK RELAY AND NETWORK");
        return 0;
    }
    if (*reply == '!') {
        snprintf(league.error, sizeof(league.error), "%.90s", reply + 1);
        return 0;
    }
    if (sscanf(reply, "%64s %18s %12s %d %25s %d %d %d %llu %15s %18s %18s %d %d %15s %d", token, league.name,
               league.season, &league.rating, league.badge, &league.wins, &league.losses, &league.draws,
               &league.id, league.state, league.host, league.guest, &league.code, &league.submitted,
               league.last, &league.delta) != 16) {
        strcpy(league.error, "INVALID LEAGUE RESPONSE");
        return 0;
    }
    if (!*league.key) {
        if (strlen(token) != 64 || strspn(token, "0123456789abcdef") != 64)
            return 0;
#ifdef __PS4__
        FILE *f = fopen(league.path, "w");
#else
        FILE *f = fopen(league.path, "wx");
        if (f && fchmod(fileno(f), 0600)) {
            fclose(f);
            f = NULL;
        }
#endif
        int saved = f && fputs(token, f) >= 0;
        if (f && fclose(f))
            saved = 0;
        if (!saved) {
            strcpy(league.error, "PROFILE NOT SAVED - CHECK USERS FOLDER");
            return 0;
        }
        strcpy(league.key, token);
    }
    league.count = 0;
    for (char *p = strchr(reply, '\n'); p && league.count < 64; p = strchr(p + 1, '\n')) {
        LeaguePlayer *a = &league.players[league.count];
        if (sscanf(p + 1, "%d %18s %d %d", &a->rank, a->name, &a->rating, &a->flags) == 4)
            league.count++;
    }
    char *space = strchr(league.badge, '_');
    if (space)
        *space = ' ';
    league.error[0] = 0;
#ifndef __PS4__
    fprintf(stderr, "[league] %s rating=%d players=%d\n", league.state, league.rating, league.count);
#endif
    return 1;
}

static int league_wait(const sc2_es_lobby_snapshot_t *s) {
    if (s->is_host && s->room_code && league.code != s->room_code) {
        char msg[64];
        snprintf(msg, sizeof(msg), "code %llu %u", league.id, s->room_code);
        if (!league_api(msg))
            return -1;
    }
    /* Notice a cancelled pairing before starting an abandoned room. */
    if (!s->starting && ++league.room_poll >= 120) {
        league.room_poll = 0;
        if (!league_api("view") || !league.id)
            return -1;
    }
    return waiting(s);
}

static void league_load(const char *root) {
    sc2_league_disconnect();
    memset(&league, 0, sizeof(league));
    snprintf(league.path, sizeof(league.path), "%s/Users/League-%s.profile", root,
             frontend_online ? "Online" : "LAN");
    FILE *f = fopen(league.path, "r");
    if (f) {
        if (fscanf(f, "%64[0123456789abcdef]", league.key) != 1 || strlen(league.key) != 64)
            strcpy(league.error, "PROFILE FILE DAMAGED");
        fclose(f);
        if (!*league.error)
            league_api("view");
    }
}

static int league_menu(const char *root, unsigned long long concession) {
    coop_lobby = 0;
    char nick[13] = "PILOT", line[96], action[64];
    const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_ ";
    int pos = 0, cursor = 0, page = 0, race = 0, outcome = 0, launch = 0;
    unsigned refresh = 0;
    league_load(root);
    while (!quit) {
        int logged = *league.name && *league.key;
        int paired = !strcmp(league.state, "paired");
        int host = !strcmp(league.name, league.host);
        int report = !strcmp(league.state, "report") && !league.submitted;
        if (concession && logged && league.id == concession && report) {
            snprintf(action, sizeof(action), "concede %llu", concession);
            concession = 0;
            league_api(action);
            continue;
        }
        int pending = !strcmp(league.state, "waiting") || paired;
        if (logged && paired && (host || league.code) && !*league.error) {
            sc2_es_selection_t pick = {0};
            strcpy(pick.map, "Melee/Simple64_WoL.SC2Map");
            strcpy(pick.ranked_name, league.name);
            pick.league_id = league.id;
            pick.invite = 1;
            pick.host = host;
            pick.code = league.code;
            pick.race = race;
            pick.speed = 2;
            pick.online = frontend_online;
            if (sc2_es_pair(root, &pick, league_wait) > 0) {
                launch = 1;
                break;
            }
            snprintf(action, sizeof(action), "cancel %llu", league.id);
            league_api(action);
            continue;
        }
        base(page ? "SEASON STANDINGS" : "COMMUNITY LEAGUE");
        label(415, 70, 1, frontend_online ? "ONLINE" : "LAN", SEA);
        label(470, 70, 1, NETWORK_KEY " SWITCH", BLUE);
        if (!logged) {
            label(50, 114, 2, *league.key ? "RECONNECT PROFILE" : "CHOOSE A PILOT NAME", ICE);
            for (int i = 0; i < 12; i++) {
                box(50 + i * 44, 155, 38, 43, i == pos ? RGB(20, 100, 114) : RGB(14, 44, 66));
                char ch[2] = {nick[i] ? nick[i] : ' ', 0};
                label(61 + 44 * i, 166, 3, ch, i == pos ? SEA : ICE);
            }
            label(50, 226, 1, "LEFT/RIGHT MOVE    UP/DOWN LETTER    2-12 CHARACTERS", BLUE);
            label(50, 252, 1, "USE ONLY ON A TRUSTED NETWORK. PROFILE SAVED ON THIS DEVICE.", GOLD);
        } else if (page) {
            for (int i = 0; i < 6; i++) {
                int index = cursor / 6 * 6 + i;
                if (index >= league.count)
                    break;
                LeaguePlayer *p = &league.players[index];
                snprintf(line, sizeof(line), "#%02d  %-18s  %d", p->rank, p->name, p->rating);
                box(34, 99 + i * 32, 572, 29, index == cursor ? RGB(22, 76, 108) : RGB(12, 35, 55));
                label(45, 106 + i * 32, 2, line, ICE);
                int relation = p->flags & 6;
                label(445, 110 + i * 32, 1,
                      !strcmp(p->name, league.name) ? "YOU"
                      : relation == 6               ? "FRIENDS"
                      : relation == 4               ? "ACCEPT"
                      : relation == 2               ? "PENDING"
                                                    : "+ FRIEND",
                      SEA);
                label(540, 110 + i * 32, 1, p->flags & 1 ? "ONLINE" : "AWAY", BLUE);
            }
        } else {
            snprintf(line, sizeof(line), "S%s   %s   %d MMR", league.season, league.name, league.rating);
            label(40, 102, 2, line, SEA);
            snprintf(line, sizeof(line), "%s    %dW %dL %dD    LAST %s %+d", league.badge, league.wins,
                     league.losses, league.draws, league.last, league.delta);
            label(41, 132, 1, line, GOLD);
            /* Five placement marks, then a division crest. */
            int placed = league.wins + league.losses + league.draws;
            for (int i = 0; i < 5; i++)
                box(488 + 23 * i, 130, 18, 5, i < placed ? SEA : RGB(36, 68, 84));
            if (placed >= 5) {
                unsigned crest = !strcmp(league.badge, "Bronze")     ? RGB(215, 136, 85)
                                 : !strcmp(league.badge, "Silver")   ? ICE
                                 : !strcmp(league.badge, "Gold")     ? GOLD
                                 : !strcmp(league.badge, "Platinum") ? SEA
                                 : !strcmp(league.badge, "Diamond")  ? BLUE
                                 : !strcmp(league.badge, "Master")   ? RGB(203, 151, 255)
                                                                     : RGB(252, 107, 89);
                for (int i = 0; i < 11; ++i) {
                    box(549 + i, 102 + i, 23 - 2 * i, 2, crest);
                    box(549 + i, 122 - i, 23 - 2 * i, 2, crest);
                }
            }
            const char *answers[] = {"I WON", "I LOST", "DRAW", "LEAVE - NO CONTEST"};
            row(2, cursor == 0, report ? "REPORT RESULT" : "RANKED 1V1",
                report             ? answers[outcome]
                : pending          ? "CANCEL SEARCH"
                : league.submitted ? "AWAITING RESULT"
                : league.id        ? "IN PROGRESS"
                                   : "FIND OPPONENT",
                1);
            row(3, cursor == 1, "YOUR RACE", races[race], !league.id);
            row(4, cursor == 2, "UNRANKED", "QUICK MATCH", !league.id);
            row(5, cursor == 3, "COMMUNITY", "STANDINGS + FRIENDS", 1);
            if (!*league.error)
                label(36, 299, 1,
                      report    ? "LEFT/RIGHT CHOOSE    DISCONNECTED? NO CONTEST LEAVES WITHOUT POINTS"
                      : pending ? "SEARCHING FOR A MATCH ON SIMPLE64..."
                                : "SIMPLE64    /    FASTER    /    FIVE PLACEMENTS",
                      BLUE);
        }
        if (*league.error)
            label(35, 299, 1, league.error, GOLD);
        label(35, 333, 1,
              page ? ACTION " FRIEND ACTION     " BACK " LEAGUE" : ACTION " CONFIRM     " BACK " MAIN MENU",
              ICE);
        int k = frame();
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
        if (k == LB_NETWORK && !league.id) {
            concession = 0;
            frontend_online = !frontend_online;
            league_load(root);
            page = cursor = 0;
            continue;
        }
        if (k == LB_BACK) {
            if (page) {
                page = 0;
                cursor = 3;
                continue;
            }
            if (pending) {
                snprintf(action, sizeof(action), "cancel %llu", league.id);
                league_api(action);
            }
            break;
        }
        if (!logged) {
            if (k == LB_RIGHT && pos < 11 && pos < (int)strlen(nick))
                pos++;
            if (k == LB_LEFT && pos)
                pos--;
            if (k == LB_UP || k == LB_DOWN) {
                int i = (int)(strchr(alphabet, nick[pos] ? nick[pos] : ' ') - alphabet);
                nick[pos] = alphabet[(i + (k == LB_UP ? 1 : 37)) % 38];
                if (nick[pos] == ' ')
                    memset(nick + pos, 0, sizeof(nick) - pos);
            }
            if (k == LB_OK) {
                snprintf(action, sizeof(action), "register %s", nick);
                if (*league.key)
                    league_api("view");
                else if (strlen(nick) >= 2)
                    league_api(action);
                else
                    strcpy(league.error, "CHOOSE AT LEAST TWO LETTERS");
            }
            continue;
        }
        if (!k && ++refresh >= 65) {
            refresh = 0;
            if (league_api("view") && page && cursor >= league.count)
                cursor = 0;
            continue;
        }
        int count = page ? league.count : 4;
        if (count && (k == LB_UP || k == LB_DOWN))
            cursor = (cursor + (k == LB_UP ? count - 1 : 1)) % count;
        if (page) {
            if (k == LB_OK && cursor < league.count && strcmp(league.players[cursor].name, league.name)) {
                snprintf(action, sizeof(action), "friend %s", league.players[cursor].name);
                league_api(action);
            }
            continue;
        }
        if (k == LB_LEFT || k == LB_RIGHT) {
            int d = k == LB_LEFT ? 3 : 1;
            if (cursor == 0 && report)
                outcome = (outcome + d) % 4;
            if (cursor == 1 && !league.id)
                race = (race + d) % 4;
        }
        if (k != LB_OK)
            continue;
        if (cursor == 3) {
            page = 1;
            cursor = 0;
            continue;
        }
        if (cursor == 1 && !league.id) {
            race = (race + 1) % 4;
            continue;
        }
        if (cursor == 0 && pending) {
            snprintf(action, sizeof(action), "cancel %llu", league.id);
            league_api(action);
        } else if (cursor == 0 && report) {
            const char *other = host ? league.guest : league.host;
            const char *values[] = {league.name, other, "=", "-"};
            snprintf(action, sizeof(action), "report %llu %s", league.id, values[outcome]);
            league_api(action);
        } else if (!league.id && (cursor == 0 || cursor == 2)) {
            if (!installed(root, "Maps/Melee/Simple64_WoL.SC2Map/MapInfo")) {
                strcpy(league.error, "INSTALL SIMPLE64_WOL FIRST");
                continue;
            }
            if (cursor == 0)
                league_api("ranked");
            else {
                sc2_es_selection_t pick = {0};
                strcpy(pick.map, "Melee/Simple64_WoL.SC2Map");
                strcpy(pick.ranked_name, league.name);
                pick.quick = 1;
                pick.race = race;
                pick.speed = 2;
                pick.online = frontend_online;
                if (sc2_es_pair(root, &pick, waiting) > 0) {
                    launch = 1;
                    break;
                }
            }
        }
    }
    sc2_league_disconnect();
    memset(&league, 0, sizeof(league));
    return launch;
}
