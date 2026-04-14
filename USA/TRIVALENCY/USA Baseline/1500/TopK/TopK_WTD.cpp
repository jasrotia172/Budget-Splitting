#include <iostream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <queue>
#include <random>
#include <cfloat>
#include <chrono>

using namespace std;
fstream fout;

static mt19937 rng(random_device{}());

/* ===================== DATA STRUCTURES ===================== */

struct Billboard
{
    int id; // CSV ROW NUMBER (starts from 2)
    double latitude;
    double longitude;
    string start_time;
    string end_time;
    double influence;
    int num_influence;
    double cost;
};

vector<Billboard> billboards;
unordered_map<int, vector<int>> social_graph;
unordered_set<int> social_network_users;
unordered_map<int, int> node_degrees;
unordered_map<int, unordered_map<int, double>> user_billboard_influence;

double SUM_DEG = 0.0;
unordered_map<int, vector<pair<int,double>>> social_graph_prob;

unordered_map<int, double> bbInf;
unordered_map<int, double> bbCost;


/* ===================== CSV PARSER ===================== */

vector<vector<string>> parseCSV(const string &filename)
{
    vector<vector<string>> data;
    ifstream file(filename);
    string line;

    getline(file, line); // skip header

    while (getline(file, line))
    {
        vector<string> row;
        string cell;
        stringstream ss(line);

        while (getline(ss, cell, ','))
            row.push_back(cell);

        data.push_back(row);
    }
    return data;
}

/* ===================== LOAD BILLBOARDS ===================== */
void loadBillboardData(const string &filename)
{
    ifstream file(filename);
    if (!file.is_open())
    {
        cerr << "Error: Could not open " << filename << "\n";
        return;
    }

    billboards.clear();

    string line;
    getline(file, line); // skip header

    while (getline(file, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        vector<string> cols;
        string cell;

        while (getline(ss, cell, ','))
            cols.push_back(cell);

        // Need at least up to B_Cost (index 10)
        if (cols.size() < 12)
            continue;

        try
        {
            Billboard bb;

            // 🔴 Billboard ID = B_index column
            bb.id = stoi(cols[11]);      // B_index
            bb.cost = stod(cols[9]);   // B_Cost

            billboards.push_back(bb);
        }
        catch (...)
        {
            continue;
        }
    }

    file.close();

    fout << "Loaded billboard data:\n";
    fout << "  Total billboard slots: " << billboards.size() << "\n";
    fout << "  Billboard ID = B_index column\n";
}



void loadSocialNetworkData(const string &filename)
{
    auto data = parseCSV(filename);

    social_graph.clear();        // optional legacy
    social_graph_prob.clear();   // MAIN graph
    social_network_users.clear();
    node_degrees.clear();

    int total_edges = 0;

    for (const auto &row : data)
    {
        // Expected: User1, User2, Weight
        if (row.size() >= 3)
        {
            try
            {
                int u = stoi(row[0]);
                int v = stoi(row[1]);
                double p = stod(row[2]);   // 🔴 USE AS-IS

                // (Optional safety only)
                if (p < 0.0) p = 0.0;
                if (p > 1.0) p = 1.0;

                social_graph_prob[u].push_back({v, p});

                social_network_users.insert(u);
                social_network_users.insert(v);

                node_degrees[u]++;   // OUT-degree
                total_edges++;
            }
            catch (...)
            {
                continue;
            }
        }
    }

    for (int u : social_network_users)
        if (!node_degrees.count(u))
            node_degrees[u] = 0;

    SUM_DEG = 0.0;
    for (auto &p : node_degrees)
        SUM_DEG += p.second;

    fout << "Loaded social network (IC with dataset probabilities)\n";
    fout << "|V| = " << social_network_users.size()
         << ", |E| = " << total_edges
         << ", Σdeg = " << SUM_DEG << "\n";
}

void loadUserBillboardInfluence(const string &filename)
{
    ifstream file(filename);
    if (!file.is_open())
    {
        cerr << "Error: Could not open " << filename << "\n";
        return;
    }

    user_billboard_influence.clear();

    string line;
    getline(file, line); // skip header

    while (getline(file, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        string userStr, mapStr;

        // ---------- User ID ----------
        getline(ss, userStr, ',');

        int user;
        try
        {
            user = stoi(userStr);
        }
        catch (...)
        {
            continue;
        }

        // ---------- Influence map ----------
        getline(ss, mapStr);

        if (mapStr.find("set()") != string::npos)
            continue;

        // Remove quotes and braces
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '{'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '}'), mapStr.end());

        stringstream mapSS(mapStr);
        string pairStr;

        while (getline(mapSS, pairStr, ','))
        {
            stringstream pairSS(pairStr);
            string bbIndexStr, probStr;

            if (!getline(pairSS, bbIndexStr, ':'))
                continue;
            if (!getline(pairSS, probStr))
                continue;

            try
            {
                // 🔴 Billboard ID = B_index
                int billboard_id = stoi(bbIndexStr);
                double prob = stod(probStr);

                // Clamp probability
                if (prob < 0.0) prob = 0.0;
                if (prob > 1.0) prob = 1.0;

                user_billboard_influence[user][billboard_id] = prob;
            }
            catch (...)
            {
                continue;
            }
        }
    }

    file.close();

    fout << "Loaded user–billboard influence for "
         << user_billboard_influence.size()
         << " users (Billboard ID = B_index)\n";
}

// Calculate billboard influence I(S) using Independent Cascade probability model
double calculateBillboardInfluence(const unordered_set<int> &billboard_slots)
{
    if (billboard_slots.empty())
        return 0.0;

    double total_influence = 0.0;

    // For each user, calculate probability of being influenced
    for (const auto &entry : user_billboard_influence)
    {
        const unordered_map<int, double> &billboard_map = entry.second;

        double prob_not_influenced = 1.0;

        for (int bb_id : billboard_slots)
        {
            auto it = billboard_map.find(bb_id);
            if (it != billboard_map.end())
            {
                prob_not_influenced *= (1.0 - it->second);
            }
        }

        double prob_influenced = 1.0 - prob_not_influenced;
        total_influence += prob_influenced;
    }

    return total_influence;
}

// Trivalency MODEL FOR INFLUENCE OF SOCIAL NETWORK
double simulateIC_Weighted(
    const unordered_set<int> &seed_nodes,
    int monte_carlo_simulations = 1000)
{
    if (seed_nodes.empty())
        return 0.0;

    // Random generator (fixed seed for reproducibility)
    mt19937 gen(42);
    uniform_real_distribution<> dis(0.0, 1.0);

    double avg_influence = 0.0;

    for (int sim = 0; sim < monte_carlo_simulations; sim++)
    {
        unordered_set<int> activated;
        queue<int> q;

        /* ---- Initialize with seed nodes ---- */
        for (int s : seed_nodes)
        {
            activated.insert(s);
            q.push(s);
        }

        /* ---- Independent Cascade diffusion ---- */
        while (!q.empty())
        {
            int u = q.front();
            q.pop();

            auto it = social_graph_prob.find(u);
            if (it == social_graph_prob.end())
                continue;

            // Each outgoing edge gets one activation attempt
            for (const auto &edge : it->second)
            {
                int v = edge.first;
                double prob = edge.second;   // 🔴 dataset probability (AS-IS)

                if (!activated.count(v) && dis(gen) < prob)
                {
                    activated.insert(v);
                    q.push(v);
                }
            }
        }

        avg_influence += activated.size();
    }

    return avg_influence / monte_carlo_simulations;
}


// Calculate interaction effect Ψ(S, P)
double calculateInteractionEffect(
    const unordered_set<int> &billboard_slots,
    const unordered_set<int> &seed_nodes)
{
    if (billboard_slots.empty() || seed_nodes.empty())
        return 0.0;

    double interaction = 0.0;
    double delta = 0.5; // interaction strength (δ) — kept as-is

    for (const auto &entry : user_billboard_influence)
    {
        int user_id = entry.first;
        const unordered_map<int, double> &billboard_map = entry.second;

        /* ---- Billboard activation probability ---- */
        double prob_bb_not = 1.0;
        for (int bb_id : billboard_slots)
        {
            auto it = billboard_map.find(bb_id);
            if (it != billboard_map.end())
                prob_bb_not *= (1.0 - it->second);
        }
        double prob_bb = 1.0 - prob_bb_not;

        /* ---- Social activation probability (IC with dataset probs) ---- */
        double prob_sn_not = 1.0;

        for (int seed : seed_nodes)
        {
            auto git = social_graph_prob.find(seed);
            if (git == social_graph_prob.end())
                continue;

            for (const auto &edge : git->second)
            {
                int neighbor = edge.first;
                double prob = edge.second;   // 🔴 dataset probability

                if (neighbor == user_id)
                    prob_sn_not *= (1.0 - prob);
            }
        }

        double prob_sn = 1.0 - prob_sn_not;

        interaction += prob_bb * prob_sn;
    }

    return interaction;
}

// Calculate total influence Φ(S, P) = I(S) + I^G(P) + Ψ(S, P)
double calculateTotalInfluence(
    const unordered_set<int> &billboard_slots,
    const unordered_set<int> &seed_nodes)
{
    double billboard_inf = calculateBillboardInfluence(billboard_slots);
    double social_inf = simulateIC_Weighted(seed_nodes);
    double interaction = calculateInteractionEffect(billboard_slots, seed_nodes);

    return billboard_inf + social_inf + interaction;
}

/* ===================== COST FUNCTIONS ===================== */




double C_BS(int bb)
{
    uniform_real_distribution<double> dist1(0.9, 1.1);
    uniform_real_distribution<double> dist2(1.1, 1.5);

    double a = dist1(rng);
    double b = dist2(rng);
    return a * b * bbInf[bb];

}
void storeInf(int &BB){
    bbInf[BB] = calculateBillboardInfluence({BB}); 
    bbCost[BB]=C_BS(BB);
}

double C_G(int s)
{
    if (!node_degrees.count(s) || SUM_DEG == 0)
        return DBL_MAX;

    return (4.0*(double)social_network_users.size() / SUM_DEG) * node_degrees[s];
}

/* ===================== RANDOM ALLOCATION ===================== */

double BillboardOnlyInfluence(int b)
{
    return calculateBillboardInfluence({b});
}

double SeedOnlyInfluence(int s)
{
    if (!node_degrees.count(s) || node_degrees[s] == 0)
        return 0.0;
    return simulateIC_Weighted({s});
}


void TopK_Allocation(double B)
{
    unordered_set<int> S; // allocated billboards
    unordered_set<int> N; // allocated seeds

    double B_rem = B;
    int step = 1;

    /* ---------- Precompute billboard influences ---------- */
    struct BBItem
    {
        int id;
        double influence;
        double cost;
    };

    vector<BBItem> bbList;
    for(auto it : billboards){
        storeInf(it.id);
    }
    
    for (auto &bb : billboards)
    {
        double inf = BillboardOnlyInfluence(bb.id);
        double cost = bbCost[bb.id];
        bbList.push_back({bb.id, inf, cost});
    }
    

    /* ---------- Precompute seed influences ---------- */
    struct SeedItem
    {
        int id;
        double influence;
        double cost;
    };

    vector<SeedItem> seedList;
    for (int s : social_network_users)
    {
        double inf = SeedOnlyInfluence(s);
        double cost = C_G(s);

        // discard meaningless seeds
        if (inf <= 0.0 || cost <= 0.0)
            continue;

        seedList.push_back({s, inf, cost});
    }

    /* ---------- Sort once (Top-k by influence) ---------- */
    sort(bbList.begin(), bbList.end(),
         [](const BBItem &a, const BBItem &b)
         {
             return a.influence > b.influence;
         });

    sort(seedList.begin(), seedList.end(),
         [](const SeedItem &a, const SeedItem &b)
         {
             return a.influence > b.influence;
         });

    int i = 0; // billboard pointer
    int j = 0; // seed pointer

    cout << "\n===== TOP-K (INFLUENCE-ONLY, SORTED) START =====\n";
    fout << "\n===== TOP-K (INFLUENCE-ONLY, SORTED) START =====\n";

    cout << "Initial Budget = " << B_rem << endl;
    fout << "Initial Budget = " << B_rem << endl;

    /* ================= MAIN LOOP ================= */
    while (B_rem > 1 &&
           (i < (int)bbList.size() || j < (int)seedList.size()))
    {
        cout << "\n--- STEP " << step++ << " ---\n";
        fout << "\n--- STEP " << step++ << " ---\n";

        BBItem *bb = (i < (int)bbList.size()) ? &bbList[i] : nullptr;
        SeedItem *sd = (j < (int)seedList.size()) ? &seedList[j] : nullptr;

        cout << "Top Billboard Candidate: ";
        fout << "Top Billboard Candidate: ";
        if (bb)
        {
            cout << bb->id << " | Influence = " << bb->influence
                 << " | Cost = " << bb->cost << endl;
            fout << bb->id << " | Influence = " << bb->influence
                 << " | Cost = " << bb->cost << endl;
        }
        else
        {
            cout << "NONE\n";
            fout << "NONE\n";
        }

        cout << "Top Seed Candidate: ";
        fout << "Top Seed Candidate: ";
        if (sd)
        {
            cout << sd->id << " | Influence = " << sd->influence
                 << " | Cost = " << sd->cost << endl;
            fout << sd->id << " | Influence = " << sd->influence
                 << " | Cost = " << sd->cost << endl;
        }
        else
        {
            cout << "NONE\n";
            fout << "NONE\n";
        }

        bool allocated = false;

        /* ---------- Compare influences & allocate ---------- */
        if (sd && (!bb || sd->influence/sd->cost>= bb->influence/bb->cost))
        {
            // Try SEED first
            if (sd->cost <= B_rem && sd->cost>0.0)
            {
                cout << "→ Allocated SEED " << sd->id << endl;
                fout << "→ Allocated SEED " << sd->id << endl;
                N.insert(sd->id);
                B_rem -= sd->cost;
                allocated = true;
            }
            // Fallback to BILLBOARD
            else if (bb && bb->cost <= B_rem && bb->cost>0.0)
            {
                cout << "→ Allocated BILLBOARD " << bb->id << endl;
                fout << "→ Allocated BILLBOARD " << bb->id << endl;
                S.insert(bb->id);
                B_rem -= bb->cost;
                allocated = true;
            }
        }
        else if (bb)
        {
            // Try BILLBOARD first
            if (bb->cost <= B_rem)
            {
                cout << "→ Allocated BILLBOARD " << bb->id << endl;
                fout << "→ Allocated BILLBOARD " << bb->id << endl;
                S.insert(bb->id);
                B_rem -= bb->cost;
                allocated = true;
            }
            // Fallback to SEED
            else if (sd && sd->cost <= B_rem)
            {
                cout << "→ Allocated SEED " << sd->id << endl;
                fout << "→ Allocated SEED " << sd->id << endl;
                N.insert(sd->id);
                B_rem -= sd->cost;
                allocated = true;
            }
        }

        if (!allocated)
        {
            cout << "→ No feasible allocation. Candidates discarded.\n";
            fout << "→ No feasible allocation. Candidates discarded.\n";
        }

        /* ---------- ALWAYS consume candidates ---------- */
        if (bb) i++;
        if (sd) j++;

        cout << "Remaining Budget = " << B_rem << endl;
        fout << "Remaining Budget = " << B_rem << endl;
    }

    /* ================= FINAL SUMMARY ================= */

    double bb_cost = 0.0, seed_cost = 0.0;
    for (int b : S)
        bb_cost += bbCost[b];
    for (int s : N)
        seed_cost += C_G(s);

    double bb_inf = calculateBillboardInfluence(
        unordered_set<int>(S.begin(), S.end()));
    double seed_inf = simulateIC_Weighted(
        unordered_set<int>(N.begin(), N.end()));

    cout << "\n===== FINAL SUMMARY (Top-K) =====\n";
    fout << "\n===== FINAL SUMMARY (Top-K) =====\n";

    cout << "Number of Billboards allocated: " << S.size() << "\n";
    cout << "Number of Seed nodes allocated: " << N.size() << "\n";
    fout << "Number of Billboards allocated: " << S.size() << "\n";
    fout << "Number of Seed nodes allocated: " << N.size() << "\n";

    cout << "Influence from Billboards: " << bb_inf << "\n";
    cout << "Influence from Seeds: " << seed_inf << "\n";
    fout << "Influence from Billboards: " << bb_inf << "\n";
    fout << "Influence from Seeds: " << seed_inf << "\n";

    cout << "Billboard cost: " << bb_cost << "\n";
    cout << "Seed cost: " << seed_cost << "\n";
    fout << "Billboard cost: " << bb_cost << "\n";
    fout << "Seed cost: " << seed_cost << "\n";

    cout << "Total Influence = "
         << calculateTotalInfluence(
                unordered_set<int>(S.begin(), S.end()),
                unordered_set<int>(N.begin(), N.end()))
         << "\n";

    fout << "Total Influence = "
         << calculateTotalInfluence(
                unordered_set<int>(S.begin(), S.end()),
                unordered_set<int>(N.begin(), N.end()))
         << "\n";
}


/* ===================== MAIN ===================== */

int main()
{
    auto start = chrono::high_resolution_clock::now();
    fout.open("resultTopK_Budget=1500.txt", ios::out | ios::app);
loadSocialNetworkData("SN_Trivalancy_USA.csv");
    loadBillboardData("Final_BB.csv");
    loadUserBillboardInfluence("new_ub_US.csv");
    double Budget = 1500;

    TopK_Allocation(Budget);
    

    auto end = chrono::high_resolution_clock::now();
    chrono::duration<double> duration = end - start;

    cout << "\nTotal execution time: " << duration.count() << " seconds\n";
    fout << "\nTotal execution time: " << duration.count() << " seconds\n";

    fout.flush();
    fout.close();
}

// ===== FINAL SUMMARY (Top-K) =====
// Number of Billboards allocated: 21567
// Number of Seed nodes allocated: 0
// Influence from Billboards: 4995.24
// Influence from Seeds: 0
// Billboard cost: 199545
// Seed cost: 0
// Total Influence = 4995.24

// Total execution time: 224.109 seconds