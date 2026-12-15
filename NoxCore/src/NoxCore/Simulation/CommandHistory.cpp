#include "CommandHistory.h"

namespace Nox
{
    class RuntimeCommandHistory::CompoundCommand final : public IRuntimeCommand
    {
    public:
        CompoundCommand(std::string name, std::vector<std::unique_ptr<IRuntimeCommand>> commands)
            : m_Name(std::move(name)), m_Commands(std::move(commands)) {}

        const std::string& GetName() const override { return m_Name; }

        void Execute() override
        {
            for (auto& cmd : m_Commands)
                cmd->Execute();
        }

        void Undo() override
        {
            for (size_t i = m_Commands.size(); i-- > 0;)
                m_Commands[i]->Undo();
        }

    private:
        std::string m_Name;
        std::vector<std::unique_ptr<IRuntimeCommand>> m_Commands;
    };

    void RuntimeCommandHistory::Execute(std::unique_ptr<IRuntimeCommand> command)
    {
        if (!command)
            return;

        command->Execute();
        m_RedoStack.clear();

        if (m_TransactionDepth > 0)
            m_TransactionCommands.push_back(std::move(command));
        else
            PushToUndo(std::move(command));
    }

    void RuntimeCommandHistory::Execute(std::string name, std::function<void()> doFn, std::function<void()> undoFn)
    {
        Execute(std::make_unique<LambdaRuntimeCommand>(std::move(name), std::move(doFn), std::move(undoFn)));
    }

    void RuntimeCommandHistory::BeginTransaction(std::string name)
    {
        if (m_TransactionDepth == 0)
        {
            m_TransactionName = std::move(name);
            m_TransactionCommands.clear();
        }
        ++m_TransactionDepth;
    }

    void RuntimeCommandHistory::EndTransaction()
    {
        if (m_TransactionDepth == 0)
            return;
        --m_TransactionDepth;
        if (m_TransactionDepth == 0 && !m_TransactionCommands.empty())
        {
            if (m_TransactionCommands.size() == 1)
                PushToUndo(std::move(m_TransactionCommands[0]));
            else
                PushToUndo(std::make_unique<CompoundCommand>(std::move(m_TransactionName), std::move(m_TransactionCommands)));
            m_TransactionCommands.clear();
        }
    }

    void RuntimeCommandHistory::PushToUndo(std::unique_ptr<IRuntimeCommand> cmd)
    {
        if (m_UndoStack.size() >= m_MaxDepth)
            m_UndoStack.erase(m_UndoStack.begin());
        m_UndoStack.push_back(std::move(cmd));
    }

    bool RuntimeCommandHistory::Undo()
    {
        if (!CanUndo())
            return false;
        auto cmd = std::move(m_UndoStack.back());
        m_UndoStack.pop_back();
        cmd->Undo();
        m_RedoStack.push_back(std::move(cmd));
        return true;
    }

    bool RuntimeCommandHistory::Redo()
    {
        if (!CanRedo())
            return false;
        auto cmd = std::move(m_RedoStack.back());
        m_RedoStack.pop_back();
        cmd->Execute();
        PushToUndo(std::move(cmd));
        return true;
    }

    void RuntimeCommandHistory::Clear()
    {
        m_TransactionDepth = 0;
        m_TransactionCommands.clear();
        m_UndoStack.clear();
        m_RedoStack.clear();
    }
}
