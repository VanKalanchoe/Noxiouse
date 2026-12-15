#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Nox
{
    // Generic reversible command for runtime in-game Undo/Redo and networked command dispatch (GS7).
    class IRuntimeCommand
    {
    public:
        virtual ~IRuntimeCommand() = default;
        virtual const std::string& GetName() const = 0;
        virtual void Execute() = 0;
        virtual void Undo() = 0;
    };

    class LambdaRuntimeCommand final : public IRuntimeCommand
    {
    public:
        LambdaRuntimeCommand(std::string name, std::function<void()> doFn, std::function<void()> undoFn)
            : m_Name(std::move(name)), m_Do(std::move(doFn)), m_Undo(std::move(undoFn)) {}

        const std::string& GetName() const override { return m_Name; }
        void Execute() override { if (m_Do) m_Do(); }
        void Undo() override { if (m_Undo) m_Undo(); }

    private:
        std::string m_Name;
        std::function<void()> m_Do;
        std::function<void()> m_Undo;
    };

    // Runtime Undo/Redo history with nested transaction grouping (BeginTransaction / EndTransaction).
    class RuntimeCommandHistory
    {
    public:
        explicit RuntimeCommandHistory(size_t maxDepth = 128)
            : m_MaxDepth(maxDepth > 0 ? maxDepth : 1) {}

        void Execute(std::unique_ptr<IRuntimeCommand> command);
        void Execute(std::string name, std::function<void()> doFn, std::function<void()> undoFn);

        void BeginTransaction(std::string name);
        void EndTransaction();
        bool IsInTransaction() const { return m_TransactionDepth > 0; }

        bool CanUndo() const { return !m_UndoStack.empty() && m_TransactionDepth == 0; }
        bool CanRedo() const { return !m_RedoStack.empty() && m_TransactionDepth == 0; }

        bool Undo();
        bool Redo();

        size_t GetUndoCount() const { return m_UndoStack.size(); }
        size_t GetRedoCount() const { return m_RedoStack.size(); }
        void Clear();

    private:
        class CompoundCommand;

        void PushToUndo(std::unique_ptr<IRuntimeCommand> cmd);

        size_t m_MaxDepth = 128;
        uint32_t m_TransactionDepth = 0;
        std::string m_TransactionName;
        std::vector<std::unique_ptr<IRuntimeCommand>> m_TransactionCommands;

        std::vector<std::unique_ptr<IRuntimeCommand>> m_UndoStack;
        std::vector<std::unique_ptr<IRuntimeCommand>> m_RedoStack;
    };
}
