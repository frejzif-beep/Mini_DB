// MiniDB — веб-консоль: общается с JSON-API встроенного сервера.

const $ = (selector) => document.querySelector(selector);

async function api(path, options) {
  const response = await fetch(path, options);
  const text = await response.text();
  try {
    return JSON.parse(text);
  } catch (error) {
    return { ok: false, error: text || "нет ответа" };
  }
}

function renderOne(data, container) {
  if (!data.ok) {
    const box = document.createElement("div");
    box.className = "error";
    box.textContent = "ОШИБКА " + (data.error || "неизвестная ошибка");
    container.appendChild(box);
    return;
  }

  if (data.type === "select") {
    const table = document.createElement("table");

    const thead = document.createElement("thead");
    const headRow = document.createElement("tr");
    for (const column of data.columns) {
      const th = document.createElement("th");
      th.textContent = column;
      headRow.appendChild(th);
    }
    thead.appendChild(headRow);
    table.appendChild(thead);

    const tbody = document.createElement("tbody");
    for (const row of data.rows) {
      const tr = document.createElement("tr");
      for (const cell of row) {
        const td = document.createElement("td");
        if (cell === null) {
          td.textContent = "NULL";
          td.className = "null";
        } else {
          td.textContent = String(cell);
        }
        tr.appendChild(td);
      }
      tbody.appendChild(tr);
    }
    table.appendChild(tbody);
    container.appendChild(table);
  } else {
    const box = document.createElement("div");
    box.className = "ok";
    box.textContent = "OK  " + (data.summary || "");
    container.appendChild(box);
    if (data.output) {
      const pre = document.createElement("pre");
      pre.textContent = data.output;
      container.appendChild(pre);
    }
  }
}

function renderResult(data) {
  const output = $("#output");
  output.innerHTML = "";

  let totalMs = 0;
  if (data.type === "batch" && Array.isArray(data.results)) {
    for (const item of data.results) {
      renderOne(item, output);
      if (item.elapsedMs) {
        totalMs += item.elapsedMs;
      }
    }
  } else {
    renderOne(data, output);
    totalMs = data.elapsedMs || 0;
  }
  return totalMs;
}

async function loadTables() {
  const data = await api("/api/tables");
  const list = $("#tables");
  list.innerHTML = "";
  if (!data.ok) {
    list.innerHTML = '<li class="muted">не удалось получить список таблиц</li>';
    return;
  }
  $("#dbinfo").textContent = data.path || "";
  if (!data.tables.length) {
    list.innerHTML = '<li class="muted">Таблиц пока нет</li>';
    return;
  }
  for (const table of data.tables) {
    const li = document.createElement("li");

    const name = document.createElement("button");
    name.className = "link";
    name.textContent = table.name;
    name.onclick = () => {
      $("#sql").value = `SELECT * FROM ${table.name} LIMIT 50;`;
      $("#sql").focus();
    };

    const meta = document.createElement("span");
    meta.className = "muted";
    meta.textContent = `  ·  строк ${table.rowCount}`;

    const cols = document.createElement("span");
    cols.className = "cols muted";
    cols.textContent = table.columns.map((c) => `${c.name} ${c.type}`).join(", ");

    li.append(name, meta, cols);
    list.appendChild(li);
  }
}

async function run() {
  const sql = $("#sql").value.trim();
  if (!sql) {
    return;
  }
  $("#status").textContent = "выполняется…";
  const data = await api("/api/query", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ sql }),
  });
  const totalMs = renderResult(data);
  $("#status").textContent = totalMs ? `${totalMs.toFixed(2)} мс` : "";
  loadTables();
}

async function resetDatabase() {
  if (!confirm("Пересоздать базу данных? Все таблицы будут удалены.")) {
    return;
  }
  const data = await api("/api/reset", { method: "POST" });
  $("#output").innerHTML = "";
  const box = document.createElement("div");
  box.className = data.ok ? "ok" : "error";
  box.textContent = data.ok ? "OK  база пересоздана" : "ОШИБКА " + data.error;
  $("#output").appendChild(box);
  loadTables();
}

// Полный сценарий с JOIN: создаёт две таблицы, наполняет их и соединяет.
const JOIN_DEMO = [
  "CREATE TABLE departments (id INT PRIMARY KEY, name VARCHAR(20));",
  "CREATE TABLE employees (id INT PRIMARY KEY, name VARCHAR(20), dept INT, salary INT);",
  "INSERT INTO departments VALUES (1,'IT'),(2,'Sales'),(3,'HR');",
  "INSERT INTO employees VALUES (1,'Анна',1,120),(2,'Борис',1,180),(3,'Вера',2,100),(4,'Глеб',2,50);",
  "SELECT e.name AS employee, d.name AS department FROM employees e JOIN departments d ON e.dept = d.id ORDER BY employee;",
].join("\n");

const EXAMPLES = [
  ["JOIN (весь сценарий)", JOIN_DEMO],
  ["LEFT JOIN",
    "SELECT d.name AS department, e.name AS employee\nFROM departments d LEFT JOIN employees e ON e.dept = d.id\nORDER BY department;"],
  ["GROUP BY / HAVING",
    "SELECT d.name AS department, COUNT(*) AS cnt, SUM(e.salary) AS total\nFROM employees e JOIN departments d ON e.dept = d.id\nGROUP BY d.name HAVING COUNT(*) >= 2 ORDER BY total DESC;"],
  ["CREATE TABLE",
    "CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(40) NOT NULL, age INT DEFAULT 18);"],
  ["INSERT",
    "INSERT INTO users (id, name, age) VALUES (1, 'Анна', 30), (2, 'Борис', 41), (3, 'Вера', 25);"],
  ["SELECT / WHERE",
    "SELECT id, name, age FROM users WHERE age >= 30 ORDER BY age DESC;"],
  ["Агрегаты",
    "SELECT COUNT(*) AS n, AVG(age) AS avg_age, MAX(age) AS max_age FROM users;"],
  ["UPDATE",
    "UPDATE users SET age = age + 1 WHERE name = 'Анна';"],
  ["DELETE",
    "DELETE FROM users WHERE id = 3;"],
];

function buildExamples() {
  const box = $("#examples");
  for (const [label, sql] of EXAMPLES) {
    const button = document.createElement("button");
    button.textContent = label;
    button.onclick = () => {
      $("#sql").value = sql;
      $("#sql").focus();
    };
    box.appendChild(button);
  }
}

document.addEventListener("DOMContentLoaded", () => {
  buildExamples();
  loadTables();
  $("#run").onclick = run;
  $("#reset").onclick = resetDatabase;
  $("#sql").addEventListener("keydown", (event) => {
    if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
      event.preventDefault();
      run();
    }
  });
});
